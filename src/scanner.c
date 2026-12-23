/* Ablauf eines Scans. Die Befehlsfolge entspricht der des Originaltreibers
 * (Vergleich: tests/matrix.py).
 * Copyright (C) 2026 ToastKiste21
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "scanner.h"

#include <stdlib.h>
#include <string.h>

enum { BLOCK = 0x40000, SEITE_MAX = 512 * 1024 * 1024 };
enum { ART_BILD = 0x00, ART_KALIBRIERINFO = 0x60, ART_BEREIT = 0xA0, ART_DUPLEXART = 0xB2,
       ART_GAMMA = 0x81, ART_QUANT = 0x8B };

void rohseite_leeren(rohseite *r) {
    free(r->daten);
    memset(r, 0, sizeof *r);
}

void geraete_aufloesung(unsigned dpi, unsigned *x, unsigned *y) {
    *x = dpi <= 300 ? 300 : 600;
    *y = dpi <= 200 ? 200 : dpi <= 300 ? 300 : 600;
}

ir_status scanner_oeffnen(scanner *s, libusb_device *dev, uint16_t kennung, int warte_ms) {
    memset(s, 0, sizeof *s);
    ir_status r = ir_oeffnen(&s->g, dev, kennung, warte_ms);
    if (r) return r;
    s->offen = true;
    r = ir_inquiry(&s->g, &s->f);
    if (r == IR_USB || r == IR_PROTOKOLL) {
        /* Baugleiche Geraete koennen auf die Kennung der jeweils anderen Marke hoeren. */
        s->g.kennung = kennung == KENNUNG_IRIS ? KENNUNG_AVISION : KENNUNG_IRIS;
        ir_debug(1, "no reply to control ID %04x, trying %04x", kennung, s->g.kennung);
        r = ir_inquiry(&s->g, &s->f);
    }
    if (!r && (!s->f.max_breite || !s->f.max_laenge || (!s->f.farbe && !s->f.grau))) r = IR_PROTOKOLL;
    if (r) scanner_schliessen(s);
    return r;
}

void scanner_auftrag_ende(scanner *s) {
    ir_status r = IR_OK;
    if (s->offen && s->blatt_laeuft) r = ir_blatt_beenden(&s->g);
    if (s->offen && s->im_auftrag && r != IR_WEG) r = ir_auftrag_beenden(&s->g);
    if (r) ir_debug(1, "end job: %s", ir_text(r));
    s->blatt_laeuft = s->im_auftrag = s->papier_bekannt = false;
}
void scanner_schliessen(scanner *s) {
    if (!s->offen) return;
    scanner_auftrag_ende(s);
    for (int i = 0; i < 2; i++) rohseite_leeren(&s->seite[i]);
    ir_schliessen(&s->g);
    s->offen = false;
}

static bool ist_jpeg(const scanner *s, bool farbe) { return farbe ? s->f.jpeg_farbe : s->f.jpeg_grau; }

static ir_status fenster_senden(scanner *s, const auftrag *a) {
    unsigned x, y;
    geraete_aufloesung(a->dpi, &x, &y);
    uint32_t breite = s->f.max_breite, pixel = (breite * x + 299) / 300, zeilen = (uint32_t)((uint64_t)a->laenge * y / 300);
    uint8_t w[96] = { 0 };
    w[0x02] = 2;                                 /* Version */
    setze16(w + 0x03, sizeof w);
    setze16(w + 0x05, 300);                      /* Basis der Masse */
    setze32(w + 0x0f, breite);
    setze32(w + 0x13, a->laenge);
    setze16(w + 0x17, x);
    setze16(w + 0x19, y);
    setze32(w + 0x1b, pixel);
    setze32(w + 0x1f, zeilen);
    setze32(w + 0x23, a->farbe ? pixel * 3 : pixel);
    setze32(w + 0x27, !a->farbe ? 0x10 : ist_jpeg(s, true) ? 0x80 : 0x40);
    setze16(w + 0x2b, a->seiten);
    if (ist_jpeg(s, a->farbe)) {
        w[0x2d] = 3;
        w[0x2e] = a->farbe ? 2 : 4;
        w[0x2f] = 0x84;                          /* Tabellen kommen vom Rechner */
    }
    w[0x32] = w[0x33] = 0x80;                    /* Kontrast, Helligkeit: neutral, macht der Rechner */
    w[0x35] = 0xff;                              /* Lichter */
    w[0x38] = 0x80;                              /* Schwelle */
    w[0x3b] = 1;                                 /* Hintergrundzeilen */
    if (a->doppeleinzug) w[0x3e] |= 0x10;
    w[0x3f] = 0x05;                              /* bis Blattende, Stapel */
    return ir_fenster(&s->g, w);
}

static ir_status gamma_senden(scanner *s) {
    for (int kanal = 0; kanal < 3; kanal++) {
        uint8_t t[8 + 256] = { 0, 0, 1, 1, 8, 0, (uint8_t)kanal, 8 };
        for (int i = 0; i < 256; i++) t[8 + i] = (uint8_t)i;
        ir_status r = ir_senden(&s->g, ART_GAMMA, t, sizeof t);
        if (r) return r;
    }
    return IR_OK;
}

static ir_status kalibrierung_pruefen(scanner *s) {
    uint8_t k[0x24];
    ir_status r = ir_lesen(&s->g, ART_KALIBRIERINFO, k, sizeof k);
    if (!r && k[8] != 3)
        ir_debug(0, "scanner requests a calibration (type %u, %u pixels, %u lines), which is not implemented. "
                 "Please report streaks in the image.", k[8], be16(k + 4), k[7]);
    return r;
}

static ir_status auftrag_beginnen(scanner *s, const auftrag *a) {
    uint8_t b[7];
    bool papier;
    ir_status r = ir_papier(&s->g, &papier);
    if (r) return r;
    if (!papier) { s->g.sense = (ir_sense){ .key = 2, .code = SENSE_LEER }; return IR_SENSE; }
    if ((r = ir_auftrag_beginnen(&s->g))) return r;
    s->im_auftrag = true;
    if ((r = ir_lesen(&s->g, ART_BEREIT, b, 5))) return r;
    if (b[4] != 1) {
        ir_debug(1, "scanner not ready (state %u)", b[4]);
        s->g.sense = (ir_sense){ .key = 2 };
        return IR_SENSE;
    }
    if ((r = fenster_senden(s, a))) return r;
    s->duplex_art = 0;
    if (a->seiten == SEITE_DUPLEX) {
        if ((r = ir_lesen(&s->g, ART_DUPLEXART, b, 7))) return r;
        s->duplex_art = b[4];
        ir_debug(2, "duplex transfer mode %u", s->duplex_art);
    }
    if (ist_jpeg(s, a->farbe)) {
        uint8_t q[4 + 128] = { 0, 0, 1, 0x84 };
        unsigned x, y;
        geraete_aufloesung(a->dpi, &x, &y);
        bild_quant(s->quant, a->dpi <= 100 ? 92 : x > 300 ? 85 : 90);
        memcpy(q + 4, s->quant, sizeof s->quant);
        if ((r = ir_senden(&s->g, ART_QUANT, q, sizeof q))) return r;
    }
    if ((r = kalibrierung_pruefen(s)) || (r = gamma_senden(s))) return r;
    s->a = *a;
    return IR_OK;
}

static bool gleich(const auftrag *a, const auftrag *b) {
    return a->farbe == b->farbe && a->seiten == b->seiten && a->dpi == b->dpi && a->laenge == b->laenge &&
           a->doppeleinzug == b->doppeleinzug;
}

/* Platz fuer n weitere Byte */
static ir_status platz(rohseite *p, size_t n) {
    if (p->n + n > SEITE_MAX) return IR_PROTOKOLL;
    if (p->n + n <= p->platz) return IR_OK;
    size_t neu = p->platz ? p->platz * 2 : 4 * BLOCK;
    while (neu < p->n + n) neu *= 2;
    uint8_t *d = realloc(p->daten, neu);
    if (!d) return IR_SPEICHER;
    p->daten = d;
    p->platz = neu;
    return IR_OK;
}

typedef struct { bool vorn_ende, seitenende, stapelende; } blockende;

/* Einen Block lesen und an die Seite haengen */
static ir_status block_lesen(scanner *s, rohseite *p, blockende *e) {
    memset(e, 0, sizeof *e);
    ir_status r = platz(p, BLOCK);
    if (r) return r;
    r = ir_lesen(&s->g, ART_BILD, p->daten + p->n, BLOCK);
    if (r != IR_SENSE) {
        if (!r) p->n += BLOCK;
        return r;
    }
    const ir_sense *x = &s->g.sense;
    switch (x->code) {
    case SENSE_DOPPELEINZUG:
        if (s->a.doppeleinzug) return IR_SENSE;
        p->n += BLOCK;                           /* nicht verlangt: Block ist gueltig, weiter */
        return IR_OK;
    case SENSE_SEITENENDE_DOPPEL:
        if (s->a.doppeleinzug) return IR_SENSE;
        break;
    case SENSE_SEITE_VORN_ENDE: e->vorn_ende = true; break;
    case SENSE_STAPELENDE: e->stapelende = true; break;
    case SENSE_SEITENENDE: case SENSE_LEERSEITE: break;
    default: return IR_SENSE;
    }
    e->seitenende = true;
    p->n += x->gueltig < BLOCK ? x->gueltig : BLOCK;
    if (x->breite && x->hoehe) { p->breite = x->breite; p->hoehe = x->hoehe; p->groesse_bekannt = true; }
    p->dri = x->dri;
    ir_debug(2, "page: %ux%u, %zu bytes", p->breite, p->hoehe, p->n);
    return IR_OK;
}

static ir_status blatt_lesen(scanner *s) {
    int seiten = s->a.seiten == SEITE_DUPLEX ? 2 : 1, dran = 0;
    bool fertig[2] = { false, seiten == 1 };
    blockende e;
    while (!fertig[0] || !fertig[1]) {
        if (s->abbruch) return IR_ABBRUCH;
        ir_status r = block_lesen(s, &s->seite[dran], &e);
        if (r) return r;
        if (e.seitenende) fertig[dran] = true;
        if (e.stapelende) s->papier_bekannt = true, s->papier = false;
        /* Art 0 und 7: Bloecke abwechselnd vorn/hinten. Art 4 bis 6: erst ganz vorn, dann ganz hinten. */
        bool abwechselnd = s->duplex_art == 0 || s->duplex_art == 7;
        if (seiten == 2 && !fertig[1 - dran] && (abwechselnd || fertig[dran])) dran = 1 - dran;
    }
    return IR_OK;
}

ir_status scanner_blatt(scanner *s, const auftrag *a) {
    unsigned x, y;
    ir_status r;
    for (int i = 0; i < 2; i++) rohseite_leeren(&s->seite[i]);
    if (s->im_auftrag && !gleich(&s->a, a)) scanner_auftrag_ende(s);
    if (!s->im_auftrag) {
        if ((r = auftrag_beginnen(s, a))) goto fehler;
    } else {
        /* "Leer" kann veraltet sein: Inzwischen kann jemand nachgelegt haben */
        if (!(s->papier_bekannt && s->papier) && (r = ir_papier(&s->g, &s->papier))) goto fehler;
        if (!s->papier) {
            s->g.sense = (ir_sense){ .key = 2, .code = SENSE_LEER };
            r = IR_SENSE;
            goto fehler;
        }
        if ((r = fenster_senden(s, a)) || (r = gamma_senden(s)) || (r = kalibrierung_pruefen(s))) goto fehler;
    }
    if (a->seiten == SEITE_DUPLEX && s->duplex_art >= 1 && s->duplex_art <= 3) {
        ir_debug(0, "duplex transfer mode %u is not implemented, please report this", s->duplex_art);
        r = IR_PROTOKOLL;
        goto fehler;
    }
    geraete_aufloesung(a->dpi, &x, &y);
    for (int i = 0; i < 2; i++) {
        rohseite *p = &s->seite[i];
        p->farbe = a->farbe;
        p->jpeg = ist_jpeg(s, a->farbe);
        p->breite = (s->f.max_breite * x + 299) / 300;
        p->hoehe = (uint32_t)((uint64_t)a->laenge * y / 300);
        memcpy(p->quant, s->quant, sizeof p->quant);
    }
    if (s->abbruch) { r = IR_ABBRUCH; goto fehler; }
    s->papier_bekannt = false;
    if ((r = ir_blatt_starten(&s->g))) goto fehler;
    s->blatt_laeuft = true;
    if ((r = blatt_lesen(s))) goto fehler;
    s->blatt_laeuft = false;
    r = ir_blatt_beenden(&s->g);
    if (r == IR_SENSE && s->g.sense.code == SENSE_DOPPELEINZUG && !a->doppeleinzug) r = IR_OK;
    if (r) goto fehler;
    if (s->abbruch) { r = IR_ABBRUCH; goto fehler; }
    if (!s->papier_bekannt) {
        /* Ein Fehler hier betrifft erst das naechste Blatt */
        if (!ir_papier(&s->g, &s->papier)) s->papier_bekannt = true;
    }
    return IR_OK;

fehler:;
    ir_sense merken = s->g.sense;
    ir_debug(r == IR_SENSE && merken.code == SENSE_LEER ? 2 : 1, "sheet: %s, code %04x", ir_text(r), merken.code);
    if (r == IR_WEG) s->im_auftrag = s->blatt_laeuft = false;
    scanner_auftrag_ende(s);
    s->g.sense = merken;
    for (int i = 0; i < 2; i++) rohseite_leeren(&s->seite[i]);
    return r;
}
