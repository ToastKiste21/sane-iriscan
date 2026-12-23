/* USB-Uebertragung und Befehle, siehe docs/protocol.md
 * Copyright (C) 2026 ToastKiste21
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "protokoll.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { BEF_INQUIRY = 0xE2, BEF_SENSE = 0xE3, BEF_FENSTER = 0xE4, BEF_START = 0xE6, BEF_ENDE = 0xE7,
       BEF_PAPIER = 0xE8, BEF_LESEN = 0xA8, BEF_SENDEN = 0xAA };
enum { FRIST_KURZ = 15000, FRIST_LANG = 90000, FRIST_LEEREN = 200, SENSE_LAENGE = 0x2C, INQUIRY_MAX = 1024 };

static int debug_stufe;

void ir_debug_init(void) {
    const char *e = getenv("SANE_DEBUG_IRISCAN");
    debug_stufe = e ? atoi(e) : 0;
}
void ir_debug(int stufe, const char *fmt, ...) {
    if (stufe > debug_stufe) return;
    va_list a;
    va_start(a, fmt);
    fputs("[iriscan] ", stderr);
    vfprintf(stderr, fmt, a);
    fputc('\n', stderr);
    va_end(a);
}
const char *ir_text(ir_status s) {
    static const char *t[] = { "ok", "USB error", "device is gone", "device busy", "access denied",
                               "unexpected reply", "device reported a condition", "out of memory", "cancelled" };
    return (unsigned)s < sizeof t / sizeof *t ? t[s] : "?";
}

static void schlafe(int ms) { nanosleep(&(struct timespec){ ms / 1000, ms % 1000 * 1000000L }, NULL); }

static ir_status usb_fehler(int r) {
    switch (r) {
    case 0: return IR_OK;
    case LIBUSB_ERROR_NO_DEVICE: return IR_WEG;
    case LIBUSB_ERROR_BUSY: return IR_BELEGT;
    case LIBUSB_ERROR_ACCESS: return IR_RECHTE;
    case LIBUSB_ERROR_NO_MEM: return IR_SPEICHER;
    default: return IR_USB;
    }
}

/* Bulk in einem Rutsch; Teiluebertragungen werden fortgesetzt */
static ir_status bulk(ir_geraet *g, uint8_t ep, uint8_t *d, uint32_t n, int frist) {
    while (n) {
        int k = 0, r = libusb_bulk_transfer(g->usb, ep, d, (int)n, &k, (unsigned)frist);
        if (r) {
            ir_debug(1, "Bulk 0x%02x: %s (%d of %u bytes)", ep, libusb_error_name(r), k, n);
            return usb_fehler(r);
        }
        if (k <= 0) return IR_PROTOKOLL;
        d += k;
        n -= (uint32_t)k;
    }
    return IR_OK;
}

static ir_status sense_holen(ir_geraet *g);

/* Befehl, Daten, Status. pruefe: Antwort muss mit der Kennung beginnen. */
static ir_status befehl(ir_geraet *g, uint8_t c[12], uint8_t *aus, uint32_t n_aus, uint8_t *ein, uint32_t n_ein,
                        bool pruefe, int frist) {
    uint8_t st[3];
    ir_status s;
    setze16(c + 1, g->kennung);
    ir_debug(4, "command %02x type %02x%02x, %u/%u bytes, %02x", c[0], c[3], c[4], n_aus, n_ein, c[11]);
    int r = libusb_control_transfer(g->usb, 0x40, 4, 0, 0, c, 12, FRIST_KURZ);
    if (r != 12) {
        ir_debug(1, "command %02x: %s", c[0], r < 0 ? libusb_error_name(r) : "incomplete");
        s = r < 0 ? usb_fehler(r) : IR_USB;
        goto gestoert;
    }
    if (n_aus && (s = bulk(g, g->ep_aus, aus, n_aus, FRIST_KURZ))) goto gestoert;
    if (n_ein) {
        if ((s = bulk(g, g->ep_ein, ein, n_ein, frist))) goto gestoert;
        if (pruefe && be16(ein) != g->kennung) {
            ir_debug(1, "command %02x: reply starts with %02x%02x instead of %04x", c[0], ein[0], ein[1], g->kennung);
            s = IR_PROTOKOLL;
            goto gestoert;
        }
    }
    if ((s = bulk(g, g->ep_ein, st, 3, frist))) goto gestoert;
    if (be16(st) != g->kennung || (st[2] != 0 && st[2] != 2)) {
        ir_debug(1, "command %02x: status %02x %02x %02x", c[0], st[0], st[1], st[2]);
        s = IR_PROTOKOLL;
        goto gestoert;
    }
    if (st[2] == 0) return IR_OK;
    if (c[0] == BEF_SENSE) return IR_PROTOKOLL;
    s = sense_holen(g);
    return s ? s : IR_SENSE;

gestoert:
    if (s != IR_WEG) {
        libusb_clear_halt(g->usb, g->ep_ein);
        libusb_clear_halt(g->usb, g->ep_aus);
        /* Rest der Antwort verwerfen, sonst gilt er als Beginn der naechsten */
        uint8_t rest[4096];
        for (int i = 0, k = 1; i < 256 && k > 0; i++) {
            k = 0;
            if (libusb_bulk_transfer(g->usb, g->ep_ein, rest, sizeof rest, &k, FRIST_LEEREN)) break;
        }
    }
    return s;
}

static ir_status sense_holen(ir_geraet *g) {
    uint8_t c[12] = { BEF_SENSE }, a[SENSE_LAENGE];
    ir_sense *x = &g->sense;
    c[10] = SENSE_LAENGE;
    ir_status s = befehl(g, c, NULL, 0, a, sizeof a, true, FRIST_KURZ);
    if (s) return s;
    memset(x, 0, sizeof *x);
    if ((a[4] & 0x7f) != 0x70 && (a[4] & 0x7f) != 0x7f) return IR_PROTOKOLL;
    x->key = a[5] & 0xf;
    x->code = be16(a + 7);
    x->gueltig = be32(a + 9);
    x->breite = be32(a + 0x13);
    x->hoehe = be32(a + 0x17);
    x->groesse = be32(a + 0x1b);
    x->dri = be16(a + 0x1f);
    x->zeile = be32(a + 0x21);
    ir_debug(2, "sense: key %x, code %04x, valid %u, image %ux%u, %u bytes, DRI %u", x->key, x->code, x->gueltig,
             x->breite, x->hoehe, x->groesse, x->dri);
    return IR_OK;
}

ir_status ir_uebernehmen(ir_geraet *g, int warte_ms) {
    int r;
    while ((r = libusb_claim_interface(g->usb, 0)) == LIBUSB_ERROR_BUSY && warte_ms > 0) {
        schlafe(100);
        warte_ms -= 100;
    }
    return usb_fehler(r);
}
void ir_freigeben(ir_geraet *g) { libusb_release_interface(g->usb, 0); }

ir_status ir_oeffnen(ir_geraet *g, libusb_device *dev, uint16_t kennung, int warte_ms) {
    struct libusb_config_descriptor *k = NULL;
    memset(g, 0, sizeof *g);
    g->kennung = kennung;
    int r = libusb_open(dev, &g->usb);
    if (r) {
        ir_debug(1, "open: %s", libusb_error_name(r));
        g->usb = NULL;
        return usb_fehler(r);
    }
    if (!libusb_get_active_config_descriptor(dev, &k) || !libusb_get_config_descriptor(dev, 0, &k)) {
        if (k->bNumInterfaces && k->interface[0].num_altsetting) {
            const struct libusb_interface_descriptor *i = &k->interface[0].altsetting[0];
            for (int n = 0; n < i->bNumEndpoints; n++) {
                uint8_t ep = i->endpoint[n].bEndpointAddress, art = i->endpoint[n].bmAttributes & 3;
                if (art == LIBUSB_TRANSFER_TYPE_BULK && (ep & 0x80) && !g->ep_ein) g->ep_ein = ep;
                if (art == LIBUSB_TRANSFER_TYPE_BULK && !(ep & 0x80) && !g->ep_aus) g->ep_aus = ep;
                if (art == LIBUSB_TRANSFER_TYPE_INTERRUPT && (ep & 0x80) && !g->ep_ereignis) g->ep_ereignis = ep;
            }
        }
        libusb_free_config_descriptor(k);
    }
    ir_status s = g->ep_ein && g->ep_aus ? ir_uebernehmen(g, warte_ms) : IR_PROTOKOLL;
    if (s) {
        ir_debug(1, "claim: %s", ir_text(s));
        libusb_close(g->usb);
        g->usb = NULL;
    }
    return s;
}
void ir_schliessen(ir_geraet *g) {
    if (!g->usb) return;
    ir_freigeben(g);
    libusb_close(g->usb);
    g->usb = NULL;
}

/* Zeichenkette aus der Inquiry; nur druckbares ASCII */
static void text(char ziel[33], const uint8_t *a, size_t n, size_t ab) {
    size_t i = 0;
    if (ab >= 0x10)
        for (; i < 32 && ab + i < n && a[ab + i]; i++) ziel[i] = a[ab + i] >= 32 && a[ab + i] < 127 ? (char)a[ab + i] : '?';
    while (i && ziel[i - 1] == ' ') i--;
    ziel[i] = 0;
}

static ir_status inquiry_lesen(ir_geraet *g, uint8_t *a, uint16_t n) {
    uint8_t c[12] = { BEF_INQUIRY };
    setze16(c + 9, n);
    return befehl(g, c, NULL, 0, a, n, true, FRIST_KURZ);
}

ir_status ir_inquiry(ir_geraet *g, ir_faehigkeiten *f) {
    uint8_t a[INQUIRY_MAX] = { 0 };
    memset(f, 0, sizeof *f);
    ir_status s = inquiry_lesen(g, a, 5);
    if (s) return s;
    uint16_t n = be16(a + 3);
    if (a[2] != 2 || n < 0x7e || n > sizeof a) {
        ir_debug(1, "Inquiry: version %u, length %u is not supported", a[2], n);
        return IR_PROTOKOLL;
    }
    if ((s = inquiry_lesen(g, a, n))) return s;
    text(f->hersteller, a, n, be16(a + 0x08));
    text(f->modell, a, n, be16(a + 0x0a));
    text(f->firmware, a, n, be16(a + 0x0c));
    f->max_breite = be24(a + 0x18);
    f->max_laenge = be24(a + 0x1b);
    f->min_breite = be16(a + 0x28);
    f->min_laenge = be16(a + 0x2a);
    uint32_t bild = be24(a + 0x33);
    f->grau = bild & 0x38;
    f->farbe = bild & 0x380;
    f->jpeg_farbe = bild & 0x1000;
    f->jpeg_grau = bild & 0x10000;
    f->duplex = (be16(a + 0x36) & 0x04) && (be16(a + 0x38) & 0x40);
    f->dpi_optisch = be16(a + 0x3a);
    f->ultraschall = a[0x4d] && (a[0x59] & 1);
    f->tasten_per_abfrage = a[0x7d] & 0x20;
    ir_debug(2, "Inquiry: %s / %s / %s, %ux%u, %u dpi, image types %06x, device type %04x, methods %04x", f->hersteller,
             f->modell, f->firmware, f->max_breite, f->max_laenge, f->dpi_optisch, bild, be16(a + 0x36), be16(a + 0x38));
    for (unsigned i = 0; i < n; i += 16) {
        char z[64] = "";
        for (unsigned j = i, p = 0; j < n && j < i + 16; j++) p += (unsigned)snprintf(z + p, sizeof z - p, " %02x", a[j]);
        ir_debug(3, "Inquiry %02x:%s", i, z);
    }
    return IR_OK;
}

ir_status ir_papier(ir_geraet *g, bool *vorhanden) {
    uint8_t c[12] = { BEF_PAPIER }, a[5];
    c[10] = sizeof a;
    ir_status s = befehl(g, c, NULL, 0, a, sizeof a, true, FRIST_KURZ);
    *vorhanden = !s && (a[4] & 1);
    return s;
}

static ir_status nur_befehl(ir_geraet *g, uint8_t bef, uint8_t art) {
    uint8_t c[12] = { bef };
    c[11] = art;
    return befehl(g, c, NULL, 0, NULL, 0, false, FRIST_LANG);
}
ir_status ir_auftrag_beginnen(ir_geraet *g) { return nur_befehl(g, BEF_START, 2); }
ir_status ir_auftrag_beenden(ir_geraet *g) { return nur_befehl(g, BEF_ENDE, 2); }
ir_status ir_blatt_starten(ir_geraet *g) { return nur_befehl(g, BEF_START, 0); }
ir_status ir_blatt_beenden(ir_geraet *g) { return nur_befehl(g, BEF_ENDE, 0); }

ir_status ir_fenster(ir_geraet *g, uint8_t fenster[96]) {
    uint8_t c[12] = { BEF_FENSTER };
    c[10] = 96;
    setze16(fenster, g->kennung);
    return befehl(g, c, fenster, 96, NULL, 0, false, FRIST_KURZ);
}
ir_status ir_lesen(ir_geraet *g, uint16_t art, uint8_t *daten, uint32_t laenge) {
    uint8_t c[12] = { BEF_LESEN };
    setze16(c + 3, art);
    setze32(c + 7, laenge);
    return befehl(g, c, NULL, 0, daten, laenge, art != 0, art ? FRIST_KURZ : FRIST_LANG);
}
ir_status ir_senden(ir_geraet *g, uint16_t art, uint8_t *daten, uint32_t laenge) {
    uint8_t c[12] = { BEF_SENDEN };
    setze16(c + 3, art);
    setze32(c + 7, laenge);
    return befehl(g, c, daten, laenge, NULL, 0, false, FRIST_KURZ);
}

ir_status ir_taste_lesen(ir_geraet *g, bool per_abfrage, ir_taste *t, unsigned warte_ms) {
    uint8_t a[20] = { 0 };
    const uint8_t *q = a;
    memset(t, 0, sizeof *t);
    if (per_abfrage) {
        ir_status s = ir_lesen(g, 0xA1, a, sizeof a);
        if (s) return s;
        q = a + 4;
    } else {
        int k = 0;
        if (!g->ep_ereignis) return IR_PROTOKOLL;
        int r = libusb_interrupt_transfer(g->usb, g->ep_ereignis, a, 8, &k, warte_ms);
        if (r == LIBUSB_ERROR_TIMEOUT) return IR_OK;
        if (r) return usb_fehler(r);
        if (k == 0) return IR_OK;
    }
    memcpy(t->roh, q, per_abfrage ? 7 : 8);
    for (int i = 0; i < 8; i++) t->gedrueckt |= t->roh[i] != 0;
    t->zustand = q[0];
    memcpy(t->taste, q + 1, 5);
    t->funktion = q[6];
    return IR_OK;
}
