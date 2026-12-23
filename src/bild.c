/* Bilddaten: Der Scanner liefert JPEG-Daten ohne Kopf; Tabellen, Groesse und Restart-Intervall
 * stehen in der Sense-Antwort am Seitenende. libjpeg erzeugt die Tabellen und dekodiert.
 * Copyright (C) 2026 ToastKiste21
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "bild.h"
#include "protokoll.h"

#include <math.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <jpeglib.h>
#include <jerror.h>

typedef struct { struct jpeg_error_mgr m; jmp_buf raus;
    bool   groesse_bekannt;
    double von, bis;             /* angeforderte Zeilen */
    long   nachwirkung;          /* so viele Zeilen stoert ein Schaden; -1 = bis zum Seitenende */
    long   defekt, ende;         /* erste Zeile mit Schaden / nach dem Datenende; -1 = keine */
} fehler;

static void fehler_raus(j_common_ptr c) {
    char t[JMSG_LENGTH_MAX];
    c->err->format_message(c, t);
    ir_debug(1, "JPEG: %s", t);
    longjmp(((fehler *)c->err)->raus, 1);
}
static void fehler_still(j_common_ptr c) {
    char t[JMSG_LENGTH_MAX];
    c->err->format_message(c, t);
    ir_debug(2, "JPEG: %s", t);
}

/* libjpeg fuellt beschaedigte Stellen grau und warnt nur. Unbrauchbar ist die Seite, wenn ein Schaden in den
 * angeforderten Bereich reicht. Die letzten 5 % duldet der Treiber (Blattende). Hat das Geraet keine Groesse
 * gemeldet, ist das Ende der Daten kein Schaden, sondern das Papierende. */
static void warnung(j_common_ptr c, int stufe) {
    if (stufe >= 0) return;
    c->err->num_warnings++;
    fehler_still(c);
    j_decompress_ptr d = (j_decompress_ptr)c;
    switch (c->err->msg_code) {
    case JWRN_HIT_MARKER: case JWRN_HUFF_BAD_CODE: case JWRN_JPEG_EOF: case JWRN_MUST_RESYNC:
        break;
    default: return;
    }
    fehler *e = (fehler *)c->err;
    long z = (long)d->output_scanline;
    if (!e->groesse_bekannt && d->unread_marker == JPEG_EOI) {
        if (e->ende < 0) e->ende = z;
        return;
    }
    if (e->groesse_bekannt && d->output_scanline >= d->output_height - d->output_height / 20) return;
    if (z >= e->bis || (e->nachwirkung >= 0 && z + e->nachwirkung <= e->von)) return;
    if (e->defekt < 0) e->defekt = z;
}

/* Restart-Intervall aus den Marken in den Daten bestimmen, wenn das Geraet keines meldet; 0 = keine Marken */
static uint32_t dri_suchen(const rohseite *r) {
    uint64_t marken = 0;
    for (size_t i = 0; i + 1 < r->n; i++)
        if (r->daten[i] == 0xFF && r->daten[i + 1] >= 0xD0 && r->daten[i + 1] <= 0xD7) marken++;
    if (!marken) return 0;
    uint32_t zeile = r->farbe ? (r->breite + 15) / 16 : (r->breite + 7) / 8;
    if (!r->groesse_bekannt) {                                  /* Seitenlaenge offen: uebliches Intervall annehmen */
        ir_debug(1, "JPEG: neither size nor restart interval reported; assuming %u", zeile);
        return zeile;
    }
    uint64_t mcu = (uint64_t)zeile * ((r->hoehe + 7) / 8);
    /* marken + 1 Abschnitte: kleinstes und groesstes moegliches Intervall */
    uint64_t von = (mcu + marken) / (marken + 1), bis = (mcu - 1) / marken;
    uint64_t dri = (von + zeile - 1) / zeile * zeile;           /* ueblich: ganze Blockzeilen */
    if (dri > bis) dri = von;
    ir_debug(1, "JPEG: no restart interval reported but %llu markers found; using %llu", (unsigned long long)marken, (unsigned long long)dri);
    return dri <= 0xffff ? (uint32_t)dri : 0;
}

void bild_quant(uint8_t tabelle[128], int qualitaet) {
    struct jpeg_compress_struct k;
    struct jpeg_error_mgr e;
    k.err = jpeg_std_error(&e);
    jpeg_create_compress(&k);
    k.in_color_space = JCS_RGB;
    k.input_components = 3;
    jpeg_set_defaults(&k);
    jpeg_set_quality(&k, qualitaet, TRUE);
    for (int t = 0; t < 2; t++)
        for (int i = 0; i < 64; i++) {
            unsigned v = k.quant_tbl_ptrs[t]->quantval[i];
            tabelle[t * 64 + i] = (uint8_t)(v < 4 ? 4 : v > 255 ? 255 : v);   /* Untergrenze 4 wie im Original */
        }
    jpeg_destroy_compress(&k);
}

/* Datenquelle: erst Tabellen, dann eigener Bildkopf, dann Daten, dann EOI */
typedef struct {
    struct jpeg_source_mgr m;
    const uint8_t *teil[3];
    size_t n[3];
    int i;
} quelle;
static const uint8_t EOI[2] = { 0xFF, 0xD9 };
static void q_init(j_decompress_ptr d) { (void)d; }
static boolean q_fuellen(j_decompress_ptr d) {
    quelle *q = (quelle *)d->src;
    while (q->i < 3 && !q->n[q->i]) q->i++;
    if (q->i < 3) {
        q->m.next_input_byte = q->teil[q->i];
        q->m.bytes_in_buffer = q->n[q->i++];
    } else {
        q->m.next_input_byte = EOI;
        q->m.bytes_in_buffer = 2;
    }
    return TRUE;
}
static void q_springen(j_decompress_ptr d, long n) {
    while (n > (long)d->src->bytes_in_buffer) {
        n -= (long)d->src->bytes_in_buffer;
        q_fuellen(d);
        if (((quelle *)d->src)->m.next_input_byte == EOI) return;
    }
    d->src->next_input_byte += n;
    d->src->bytes_in_buffer -= (size_t)n;
}
static void q_ende(j_decompress_ptr d) { (void)d; }

/* Standard-Huffman- und Quantisierungstabellen als "nur Tabellen"-Datenstrom */
static int tabellen(const rohseite *r, uint8_t **aus, unsigned long *n) {
    struct jpeg_compress_struct k;
    fehler e;
    *aus = NULL;
    *n = 0;
    k.err = jpeg_std_error(&e.m);
    e.m.error_exit = fehler_raus;
    if (setjmp(e.raus)) { jpeg_destroy_compress(&k); return -1; }
    jpeg_create_compress(&k);
    jpeg_mem_dest(&k, aus, n);
    k.image_width = k.image_height = 8;
    k.in_color_space = r->farbe ? JCS_RGB : JCS_GRAYSCALE;
    k.input_components = r->farbe ? 3 : 1;
    jpeg_set_defaults(&k);
    for (int t = 0; t < (r->farbe ? 2 : 1); t++) {
        unsigned q[64];
        for (int i = 0; i < 64; i++) q[i] = r->quant[t * 64 + i];
        jpeg_add_quant_table(&k, t, q, 100, TRUE);
    }
    jpeg_write_tables(&k);
    jpeg_destroy_compress(&k);
    return 0;
}

static size_t bildkopf(const rohseite *r, uint32_t dri, uint8_t *p) {
    uint8_t *a = p;
    int nk = r->farbe ? 3 : 1;
    *p++ = 0xFF; *p++ = 0xD8;
    *p++ = 0xFF; *p++ = 0xC0;                       /* SOF0 */
    setze16(p, (uint32_t)(8 + 3 * nk)); p += 2;
    *p++ = 8;
    setze16(p, r->hoehe); p += 2;
    setze16(p, r->breite); p += 2;
    *p++ = (uint8_t)nk;
    for (int i = 0; i < nk; i++) { *p++ = (uint8_t)(i + 1); *p++ = nk == 3 && i == 0 ? 0x21 : 0x11; *p++ = i ? 1 : 0; }
    if (dri) { *p++ = 0xFF; *p++ = 0xDD; *p++ = 0; *p++ = 4; setze16(p, dri); p += 2; }
    *p++ = 0xFF; *p++ = 0xDA;                       /* SOS */
    setze16(p, (uint32_t)(6 + 2 * nk)); p += 2;
    *p++ = (uint8_t)nk;
    for (int i = 0; i < nk; i++) { *p++ = (uint8_t)(i + 1); *p++ = i ? 0x11 : 0x00; }
    *p++ = 0; *p++ = 63; *p++ = 0;
    return (size_t)(p - a);
}

/* Verkleinern durch Flaechenmittel; Zeilen kommen einzeln herein */
typedef struct {
    const bild_auftrag *a;
    bild *z;
    int   kan;               /* Kanaele der Quelle */
    uint32_t sb;             /* Quellbreite */
    double fx, fy, x0, y0;   /* Quellpixel je Zielpixel, Beginn */
    float *zeile, *summe;
    double gewicht;
    int    ziel_y;
    uint32_t y;
    uint8_t kurve[256];
} skalierer;

static void kurve_bauen(uint8_t k[256], int hell, int kontrast) {
    double f = kontrast >= 0 ? 1.0 + kontrast / 100.0 * 3.0 : 1.0 + kontrast / 100.0;
    for (int i = 0; i < 256; i++) {
        double v = (i - 127.5) * f + 127.5 + hell * 1.27;
        k[i] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v + 0.5);
    }
}

static void zeile_ausgeben(skalierer *s) {
    int b = s->z->breite;
    uint8_t *o = s->z->daten + (size_t)s->ziel_y * (size_t)s->z->bytes_je_zeile;
    double g = s->gewicht > 0 ? 1.0 / s->gewicht : 0;
    int aus_kan = s->a->modus == BILD_FARBE ? 3 : 1;
    for (int x = 0; x < b; x++) {
        double v[3];
        for (int c = 0; c < s->kan; c++) v[c] = s->summe[x * s->kan + c] * g;
        if (aus_kan == 1 && s->kan == 3) v[0] = 0.299 * v[0] + 0.587 * v[1] + 0.114 * v[2];
        if (aus_kan == 3 && s->kan == 1) v[1] = v[2] = v[0];
        for (int c = 0; c < aus_kan; c++) {
            uint8_t w = s->kurve[v[c] >= 255 ? 255 : (int)(v[c] + 0.5)];
            if (s->a->modus == BILD_SW) { if (w < s->a->schwelle) o[x >> 3] |= (uint8_t)(0x80 >> (x & 7)); }
            else o[x * aus_kan + c] = w;
        }
    }
    memset(s->summe, 0, (size_t)b * (size_t)s->kan * sizeof *s->summe);
    s->gewicht = 0;
    s->ziel_y++;
}

static void zeile_verkleinern(skalierer *s, const uint8_t *q) {
    int b = s->z->breite, kan = s->kan;
    for (int x = 0; x < b; x++) {
        double von = s->x0 + x * s->fx, bis = von + s->fx;
        for (int c = 0; c < kan; c++) s->zeile[x * kan + c] = 0;
        double g = 0;
        long i1 = (long)ceil(bis - 1e-9);
        for (long i = (long)floor(von + 1e-9); i < i1; i++) {
            double w = fmin(bis, (double)i + 1) - fmax(von, (double)i);
            if (w <= 0) continue;
            g += w;
            for (int c = 0; c < kan; c++)               /* ausserhalb des Papierwegs: weiss */
                s->zeile[x * kan + c] += (float)(w * (i >= 0 && i < (long)s->sb ? q[i * kan + c] : 255));
        }
        if (g > 0) for (int c = 0; c < kan; c++) s->zeile[x * kan + c] /= (float)g;
    }
}

static void zeile_hinein(skalierer *s, const uint8_t *q) {
    double von = s->y, bis = von + 1;
    s->y++;
    if (bis <= s->y0 + 1e-9 || s->ziel_y >= s->z->hoehe) return;
    zeile_verkleinern(s, q);
    size_t n = (size_t)s->z->breite * (size_t)s->kan;
    while (s->ziel_y < s->z->hoehe) {
        double zv = s->y0 + s->ziel_y * s->fy, zb = zv + s->fy, w = fmin(bis, zb) - fmax(von, zv);
        if (w > 1e-9) {
            for (size_t i = 0; i < n; i++) s->summe[i] += (float)w * s->zeile[i];
            s->gewicht += w;
        }
        if (zb > bis + 1e-9) break;
        zeile_ausgeben(s);
    }
}

void bild_groesse(const bild_auftrag *a, int *breite, int *hoehe, int *bytes_je_zeile) {
    int b = (int)(a->breite * a->dpi + 0.5), h = (int)(a->hoehe * a->dpi + 0.5);
    if (b < 1) b = 1;
    if (h < 1) h = 1;
    *breite = b;
    *hoehe = h;
    *bytes_je_zeile = a->modus == BILD_FARBE ? b * 3 : a->modus == BILD_GRAU ? b : (b + 7) / 8;
}

static int jpeg_dekodieren(const rohseite *r, skalierer *s) {
    struct jpeg_decompress_struct d;
    fehler e;
    quelle q;
    uint8_t kopf[64], *volatile zeile = NULL, *tab = NULL;
    unsigned long n_tab = 0;
    volatile int erg = -1;
    bool eigener_kopf = r->n >= 2 && r->daten[0] == 0xFF && r->daten[1] == 0xD8;

    if (tabellen(r, &tab, &n_tab)) { free(tab); return -1; }
    memset(&q, 0, sizeof q);
    q.m.init_source = q_init;
    q.m.fill_input_buffer = q_fuellen;
    q.m.skip_input_data = q_springen;
    q.m.resync_to_restart = jpeg_resync_to_restart;
    q.m.term_source = q_ende;
    memset(&d, 0, sizeof d);
    d.err = jpeg_std_error(&e.m);
    e.m.error_exit = fehler_raus;
    e.m.output_message = fehler_still;
    e.m.emit_message = warnung;
    e.defekt = e.ende = -1;
    e.nachwirkung = -1;
    e.groesse_bekannt = r->groesse_bekannt || eigener_kopf;
    e.von = s->y0;
    e.bis = s->y0 + s->z->hoehe * s->fy;
    if (setjmp(e.raus)) goto ende;
    jpeg_create_decompress(&d);
    d.src = &q.m;
    q.teil[0] = tab;
    q.n[0] = n_tab;
    q.i = 0;
    if (jpeg_read_header(&d, FALSE) != JPEG_HEADER_TABLES_ONLY) goto ende;
    memset(q.n, 0, sizeof q.n);
    q.i = 0;
    q.m.bytes_in_buffer = 0;
    if (!eigener_kopf) { q.teil[0] = kopf; q.n[0] = bildkopf(r, r->dri ? r->dri : dri_suchen(r), kopf); }
    q.teil[1] = r->daten;
    q.n[1] = r->n;
    if (jpeg_read_header(&d, TRUE) != JPEG_HEADER_OK) goto ende;
    if (d.num_components == 3) { d.jpeg_color_space = JCS_YCbCr; d.out_color_space = JCS_RGB; }
    jpeg_start_decompress(&d);
    if (d.restart_interval)                     /* ab der naechsten Marke ist das Bild wieder in Ordnung */
        e.nachwirkung = (long)((d.restart_interval + d.MCUs_per_row - 1) / d.MCUs_per_row + 1) * d.max_v_samp_factor * DCTSIZE;
    s->kan = d.output_components;
    s->sb = d.output_width;
    if ((s->kan != 1 && s->kan != 3) || s->kan > (r->farbe ? 3 : 1)) goto ende;
    zeile = malloc((size_t)d.output_width * (size_t)d.output_components);
    if (!zeile) { erg = -2; goto ende; }
    while (d.output_scanline < d.output_height && s->ziel_y < s->z->hoehe) {
        JSAMPROW z = zeile;
        jpeg_read_scanlines(&d, &z, 1);
        if (e.ende >= 0) break;                 /* diese Zeile liegt schon hinter dem Papier */
        zeile_hinein(s, zeile);
    }
    if (!e.ende) goto ende;                     /* gar keine Bilddaten */
    if (e.defekt >= 0 && (e.ende < 0 || e.defekt < e.ende)) { ir_debug(0, "image data damaged or not understood; page discarded"); goto ende; }
    if (e.m.num_warnings && e.ende < 0) ir_debug(0, "JPEG: %ld warnings; damage is outside the scan area or at the end of the sheet", e.m.num_warnings);
    erg = 0;
ende:
    jpeg_destroy_decompress(&d);
    free(zeile);
    free(tab);
    return erg;
}

int bild_umwandeln(const rohseite *r, const bild_auftrag *a, bild *z) {
    skalierer s;
    int erg = -2;
    memset(z, 0, sizeof *z);
    memset(&s, 0, sizeof s);
    if (!r->breite || !r->hoehe || r->breite > 65500 || r->hoehe > 65500) return -1;
    bild_groesse(a, &z->breite, &z->hoehe, &z->bytes_je_zeile);
    s.a = a;
    s.z = z;
    s.fx = (double)a->geraet_x / a->dpi;
    s.fy = (double)a->geraet_y / a->dpi;
    s.x0 = a->links * a->geraet_x;
    s.y0 = a->oben * a->geraet_y;
    /* Papier kuerzer als der gewuenschte Bereich: nur vorhandene Zeilen liefern */
    double da = (r->hoehe - s.y0) / s.fy;
    bool daneben = da < 1;          /* Bereich liegt ganz unterhalb des Blatts: weisse Seite */
    if (da < z->hoehe && !daneben) z->hoehe = (int)(da + 1e-6);
    s.kan = r->farbe ? 3 : 1;
    s.sb = r->breite;
    kurve_bauen(s.kurve, a->helligkeit, a->kontrast);
    z->daten = calloc((size_t)z->hoehe, (size_t)z->bytes_je_zeile);
    s.zeile = calloc((size_t)z->breite * 3, sizeof *s.zeile);
    s.summe = calloc((size_t)z->breite * 3, sizeof *s.summe);
    if (z->daten && s.zeile && s.summe) {
        if (a->modus != BILD_SW) memset(z->daten, 255, (size_t)z->hoehe * (size_t)z->bytes_je_zeile);
        if (daneben) {
            s.ziel_y = z->hoehe;
            erg = 0;
        } else if (r->jpeg) {
            erg = jpeg_dekodieren(r, &s);
        } else {
            size_t zl = (size_t)r->breite * (size_t)s.kan;
            for (size_t p = 0; p + zl <= r->n && s.y < r->hoehe; p += zl) zeile_hinein(&s, r->daten + p);
            erg = 0;
        }
        if (!erg && s.ziel_y < z->hoehe && s.gewicht > 0) zeile_ausgeben(&s);
        if (!erg && !s.ziel_y) {
            if (!r->groesse_bekannt && s.y) s.ziel_y = z->hoehe;    /* Papier endet vor dem Bereich: weisse Seite */
            else erg = -1;
        }
        if (!erg) z->hoehe = s.ziel_y;
    }
    free(s.zeile);
    free(s.summe);
    if (erg) { free(z->daten); z->daten = NULL; }
    return erg;
}
