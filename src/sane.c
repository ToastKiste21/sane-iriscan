/* SANE-Schnittstelle von libsane-iriscan
 * Copyright (C) 2026 ToastKiste21
 * SPDX-License-Identifier: GPL-2.0-or-later */
#define sane_init                  sane_iriscan_init
#define sane_exit                  sane_iriscan_exit
#define sane_get_devices           sane_iriscan_get_devices
#define sane_open                  sane_iriscan_open
#define sane_close                 sane_iriscan_close
#define sane_get_option_descriptor sane_iriscan_get_option_descriptor
#define sane_control_option        sane_iriscan_control_option
#define sane_get_parameters        sane_iriscan_get_parameters
#define sane_start                 sane_iriscan_start
#define sane_read                  sane_iriscan_read
#define sane_cancel                sane_iriscan_cancel
#define sane_set_io_mode           sane_iriscan_set_io_mode
#define sane_get_select_fd         sane_iriscan_get_select_fd
#define sane_strstatus             sane_iriscan_strstatus
#include <sane/sane.h>
#include <sane/saneopts.h>

#include "scanner.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#ifndef IRISCAN_CONFIG_DIR
#define IRISCAN_CONFIG_DIR "/etc/sane.d"
#endif
#ifndef IRISCAN_VERSION
#define IRISCAN_VERSION "0"
#endif
#define EXPORT __attribute__((visibility("default")))
#define MM_JE_ZOLL 25.4
#define LANG_MM    3000.0       /* Obergrenze fuer lange Seiten, siehe docs/protocol.md */
#define WARTE_MS   3000

/* ---- Geraeteliste ---- */
typedef struct { uint16_t vid, pid, kennung; } usb_eintrag;
static usb_eintrag eintraege[32];
static int n_eintraege;
static libusb_context *usb;
static SANE_Device **liste;

static void liste_leeren(void) {
    for (int i = 0; liste && liste[i]; i++) {
        free((char *)liste[i]->name);
        free((char *)liste[i]->model);
        free(liste[i]);
    }
    free(liste);
    liste = NULL;
}

static void eintrag(unsigned vid, unsigned pid, unsigned kennung) {
    if (n_eintraege < (int)(sizeof eintraege / sizeof *eintraege))
        eintraege[n_eintraege++] = (usb_eintrag){ (uint16_t)vid, (uint16_t)pid, (uint16_t)kennung };
}

static bool konfig_datei(const char *ordner, size_t n) {
    char pfad[4096], z[256];
    if (!n || snprintf(pfad, sizeof pfad, "%.*s/iriscan.conf", (int)n, ordner) >= (int)sizeof pfad) return false;
    FILE *f = fopen(pfad, "r");
    if (!f) return false;
    ir_debug(2, "configuration: %s", pfad);
    while (fgets(z, sizeof z, f)) {
        unsigned v, p, k = KENNUNG_IRIS;
        char *r = strchr(z, '#');
        if (r) *r = 0;
        if (sscanf(z, " usb %x %x %x", &v, &p, &k) >= 2 && v <= 0xffff && p <= 0xffff && k && k <= 0xffff) eintrag(v, p, k);
        else if (strspn(z, " \t\r\n") != strlen(z)) ir_debug(1, "%s: cannot parse line: %s", pfad, z);
    }
    fclose(f);
    return true;
}

static void konfig_lesen(void) {
    const char *e = getenv("SANE_CONFIG_DIR");
    bool da = false;
    n_eintraege = 0;
    while (e && *e && !da) {                    /* Liste wie bei SANE; Doppelpunkt am Ende = zusaetzlich Standardorte */
        size_t n = strcspn(e, ":");
        da = konfig_datei(e, n);
        e += n;
        if (*e == ':') e++;
    }
    if (!da) konfig_datei(IRISCAN_CONFIG_DIR, strlen(IRISCAN_CONFIG_DIR));
    if (!n_eintraege) eintrag(IRISCAN_VENDOR, IRISCAN_PRO5, KENNUNG_IRIS);
}

static const usb_eintrag *passt(libusb_device *d) {
    struct libusb_device_descriptor b;
    if (libusb_get_device_descriptor(d, &b)) return NULL;
    for (int i = 0; i < n_eintraege; i++)
        if (eintraege[i].vid == b.idVendor && eintraege[i].pid == b.idProduct) return &eintraege[i];
    return NULL;
}
static void name_bauen(libusb_device *d, char *z, size_t n) {
    snprintf(z, n, "libusb:%03u:%03u", libusb_get_bus_number(d), libusb_get_device_address(d));
}

/* ---- Optionen ---- */
enum { O_ANZAHL, O_G_MODUS, O_MODUS, O_DPI, O_QUELLE, O_DOPPEL, O_G_BEREICH, O_X1, O_Y1, O_X2, O_Y2, O_MITTIG, O_LANG,
       O_G_BILD, O_HELL, O_KONTRAST, O_SCHWELLE, O_ENDE };

static const SANE_String_Const MODI[] = { SANE_VALUE_SCAN_MODE_COLOR, SANE_VALUE_SCAN_MODE_GRAY, SANE_VALUE_SCAN_MODE_LINEART, NULL };
#define Q_VORN   "ADF Front"
#define Q_HINTEN "ADF Back"
#define Q_DUPLEX "ADF Duplex"
static const SANE_Range PROZENT = { -100, 100, 1 }, STUFEN = { 0, 255, 1 };
static const SANE_Word DPI[] = { 75, 100, 150, 200, 240, 300, 400, 600 };

typedef struct {
    scanner s;
    SANE_Option_Descriptor o[O_ENDE];
    SANE_Word w[O_ENDE];                 /* Zahlen, Schalter, Index bei Zeichenketten */
    SANE_String_Const quellen[4];
    SANE_Word dpi[sizeof DPI / sizeof *DPI + 1];
    SANE_Range x, y;
    bool laeuft;                         /* zwischen sane_start und Seitenende/Abbruch */
    atomic_bool belegt;                  /* ein Aufruf arbeitet gerade mit Puffern und Geraet */
    atomic_bool bricht_ab;               /* sane_cancel raeumt gerade selbst auf */
    bool hinten_wartet;                  /* Rueckseite liegt noch bereit */
    auftrag blatt;                       /* Einstellungen, mit denen das Blatt gescannt wurde */
    bild b;
    size_t gelesen;
} griff;

static void opt(griff *h, int i, const char *name, const char *titel, const char *text, SANE_Value_Type t, SANE_Unit u) {
    SANE_Option_Descriptor *o = &h->o[i];
    o->name = name;
    o->title = titel;
    o->desc = text;
    o->type = t;
    o->unit = u;
    o->size = t == SANE_TYPE_GROUP ? 0 : (SANE_Int)sizeof(SANE_Word);
    o->cap = t == SANE_TYPE_GROUP ? 0 : SANE_CAP_SOFT_SELECT | SANE_CAP_SOFT_DETECT;
}
static void opt_liste(griff *h, int i, const SANE_String_Const *l) {
    size_t m = 0;
    for (int k = 0; l[k]; k++) if (strlen(l[k]) + 1 > m) m = strlen(l[k]) + 1;
    h->o[i].constraint_type = SANE_CONSTRAINT_STRING_LIST;
    h->o[i].constraint.string_list = l;
    h->o[i].size = (SANE_Int)m;
}
static void opt_bereich(griff *h, int i, const SANE_Range *r) {
    h->o[i].constraint_type = SANE_CONSTRAINT_RANGE;
    h->o[i].constraint.range = r;
}

static double ist_mm(uint32_t einheiten) { return einheiten * MM_JE_ZOLL / 300.0; }

static void optionen_bauen(griff *h) {
    const ir_faehigkeiten *f = &h->s.f;
    opt(h, O_ANZAHL, SANE_NAME_NUM_OPTIONS, SANE_TITLE_NUM_OPTIONS, SANE_DESC_NUM_OPTIONS, SANE_TYPE_INT, SANE_UNIT_NONE);
    h->o[O_ANZAHL].cap = SANE_CAP_SOFT_DETECT;
    h->w[O_ANZAHL] = O_ENDE;
    opt(h, O_G_MODUS, SANE_NAME_STANDARD, SANE_TITLE_STANDARD, SANE_DESC_STANDARD, SANE_TYPE_GROUP, SANE_UNIT_NONE);
    opt(h, O_MODUS, SANE_NAME_SCAN_MODE, SANE_TITLE_SCAN_MODE, SANE_DESC_SCAN_MODE, SANE_TYPE_STRING, SANE_UNIT_NONE);
    opt_liste(h, O_MODUS, f->farbe ? MODI : MODI + 1);
    opt(h, O_DPI, SANE_NAME_SCAN_RESOLUTION, SANE_TITLE_SCAN_RESOLUTION, SANE_DESC_SCAN_RESOLUTION, SANE_TYPE_INT, SANE_UNIT_DPI);
    int n = 0;
    for (size_t i = 0; i < sizeof DPI / sizeof *DPI; i++)
        if (DPI[i] <= 300 || !f->dpi_optisch || f->dpi_optisch >= 600) h->dpi[++n] = DPI[i];
    h->dpi[0] = n;
    h->o[O_DPI].constraint_type = SANE_CONSTRAINT_WORD_LIST;
    h->o[O_DPI].constraint.word_list = h->dpi;
    h->w[O_DPI] = 300;
    opt(h, O_QUELLE, SANE_NAME_SCAN_SOURCE, SANE_TITLE_SCAN_SOURCE, SANE_DESC_SCAN_SOURCE, SANE_TYPE_STRING, SANE_UNIT_NONE);
    n = 0;
    h->quellen[n++] = Q_VORN;
    if (f->duplex) { h->quellen[n++] = Q_HINTEN; h->quellen[n++] = Q_DUPLEX; }
    opt_liste(h, O_QUELLE, h->quellen);
    opt(h, O_DOPPEL, "double-feed-detection", "Double feed detection",
        "Stop when the ultrasonic sensor detects two sheets at once", SANE_TYPE_BOOL, SANE_UNIT_NONE);
    if (!f->ultraschall) h->o[O_DOPPEL].cap |= SANE_CAP_INACTIVE;

    opt(h, O_G_BEREICH, SANE_NAME_GEOMETRY, SANE_TITLE_GEOMETRY, SANE_DESC_GEOMETRY, SANE_TYPE_GROUP, SANE_UNIT_NONE);
    h->x = (SANE_Range){ 0, SANE_FIX(ist_mm(f->max_breite)), 0 };
    h->y = (SANE_Range){ 0, SANE_FIX(ist_mm(f->max_laenge)), 0 };
    static const struct { int i; const char *n, *t, *d; } g[] = {
        { O_X1, SANE_NAME_SCAN_TL_X, SANE_TITLE_SCAN_TL_X, SANE_DESC_SCAN_TL_X }, { O_Y1, SANE_NAME_SCAN_TL_Y, SANE_TITLE_SCAN_TL_Y, SANE_DESC_SCAN_TL_Y },
        { O_X2, SANE_NAME_SCAN_BR_X, SANE_TITLE_SCAN_BR_X, SANE_DESC_SCAN_BR_X }, { O_Y2, SANE_NAME_SCAN_BR_Y, SANE_TITLE_SCAN_BR_Y, SANE_DESC_SCAN_BR_Y } };
    for (int k = 0; k < 4; k++) {
        opt(h, g[k].i, g[k].n, g[k].t, g[k].d, SANE_TYPE_FIXED, SANE_UNIT_MM);
        opt_bereich(h, g[k].i, k % 2 ? &h->y : &h->x);
    }
    h->w[O_X2] = SANE_FIX(210.0) < h->x.max ? SANE_FIX(210.0) : h->x.max;
    h->w[O_Y2] = SANE_FIX(297.0) < h->y.max ? SANE_FIX(297.0) : h->y.max;
    opt(h, O_MITTIG, "center-alignment", "Center alignment",
        "Center the scan area on the feeder. Only applies while the left edge is 0; the paper guides center the sheet.",
        SANE_TYPE_BOOL, SANE_UNIT_NONE);
    h->w[O_MITTIG] = SANE_TRUE;
    opt(h, O_LANG, "long-paper", "Long paper", "Allow scan areas longer than the regular maximum (up to 300 dpi)",
        SANE_TYPE_BOOL, SANE_UNIT_NONE);

    opt(h, O_G_BILD, SANE_NAME_ENHANCEMENT, SANE_TITLE_ENHANCEMENT, SANE_DESC_ENHANCEMENT, SANE_TYPE_GROUP, SANE_UNIT_NONE);
    opt(h, O_HELL, SANE_NAME_BRIGHTNESS, SANE_TITLE_BRIGHTNESS, SANE_DESC_BRIGHTNESS, SANE_TYPE_INT, SANE_UNIT_PERCENT);
    opt(h, O_KONTRAST, SANE_NAME_CONTRAST, SANE_TITLE_CONTRAST, SANE_DESC_CONTRAST, SANE_TYPE_INT, SANE_UNIT_PERCENT);
    opt(h, O_SCHWELLE, SANE_NAME_THRESHOLD, SANE_TITLE_THRESHOLD, SANE_DESC_THRESHOLD, SANE_TYPE_INT, SANE_UNIT_NONE);
    opt_bereich(h, O_HELL, &PROZENT);
    opt_bereich(h, O_KONTRAST, &PROZENT);
    opt_bereich(h, O_SCHWELLE, &STUFEN);
    h->w[O_SCHWELLE] = 128;
    h->o[O_SCHWELLE].cap |= SANE_CAP_INACTIVE;
}

static bild_modus modus(const griff *h) {
    const char *m = h->o[O_MODUS].constraint.string_list[h->w[O_MODUS]];
    return !strcmp(m, SANE_VALUE_SCAN_MODE_COLOR) ? BILD_FARBE : !strcmp(m, SANE_VALUE_SCAN_MODE_GRAY) ? BILD_GRAU : BILD_SW;
}

static bild_auftrag bild_wunsch(const griff *h) {
    bild_auftrag a = { .modus = modus(h), .dpi = (unsigned)h->w[O_DPI], .helligkeit = h->w[O_HELL],
                       .kontrast = h->w[O_KONTRAST], .schwelle = h->w[O_SCHWELLE] };
    double x1 = SANE_UNFIX(h->w[O_X1]), x2 = SANE_UNFIX(h->w[O_X2]), y1 = SANE_UNFIX(h->w[O_Y1]), y2 = SANE_UNFIX(h->w[O_Y2]);
    if (x2 < x1) { double t = x1; x1 = x2; x2 = t; }
    if (y2 < y1) { double t = y1; y1 = y2; y2 = t; }
    a.links = x1 / MM_JE_ZOLL;
    a.oben = y1 / MM_JE_ZOLL;
    a.breite = (x2 - x1) / MM_JE_ZOLL;
    a.hoehe = (y2 - y1) / MM_JE_ZOLL;
    if (h->w[O_MITTIG] && x1 == 0) a.links = (h->s.f.max_breite / 300.0 - a.breite) / 2;
    if (a.links < 0) a.links = 0;
    geraete_aufloesung(a.dpi, &a.geraet_x, &a.geraet_y);
    return a;
}

static auftrag scan_wunsch(const griff *h) {
    const char *q = h->quellen[h->w[O_QUELLE]];
    double y = SANE_UNFIX(h->w[O_Y1] > h->w[O_Y2] ? h->w[O_Y1] : h->w[O_Y2]);
    auftrag a = { .farbe = modus(h) == BILD_FARBE, .dpi = (unsigned)h->w[O_DPI], .laenge = h->s.f.max_laenge,
                  .doppeleinzug = h->s.f.ultraschall && h->w[O_DOPPEL],
                  .seiten = !strcmp(q, Q_DUPLEX) ? SEITE_DUPLEX : !strcmp(q, Q_HINTEN) ? SEITE_HINTEN : SEITE_VORN };
    /* Immer das volle Fenster; zugeschnitten wird im Rechner. Nur lange Seiten brauchen mehr. */
    uint32_t noetig = (uint32_t)(y / MM_JE_ZOLL * 300.0 + 0.999);
    if (h->w[O_LANG] && noetig > a.laenge) a.laenge = noetig;
    return a;
}

/* ---- SANE ---- */
EXPORT SANE_Status sane_init(SANE_Int *version, SANE_Auth_Callback auth) {
    (void)auth;
    ir_debug_init();
    ir_debug(1, "libsane-iriscan " IRISCAN_VERSION);
    if (version) *version = SANE_VERSION_CODE(1, 0, 0);
    if (!usb && libusb_init(&usb)) { usb = NULL; return SANE_STATUS_IO_ERROR; }
    konfig_lesen();
    return SANE_STATUS_GOOD;
}

EXPORT void sane_exit(void) {
    liste_leeren();
    if (usb) libusb_exit(usb);
    usb = NULL;
}

EXPORT SANE_Status sane_get_devices(const SANE_Device ***aus, SANE_Bool nur_lokal) {
    (void)nur_lokal;
    libusb_device **d = NULL;
    liste_leeren();
    if (!usb) return SANE_STATUS_INVAL;
    ssize_t n = libusb_get_device_list(usb, &d);
    liste = calloc((size_t)(n > 0 ? n : 0) + 1, sizeof *liste);
    if (!liste) { if (n >= 0) libusb_free_device_list(d, 1); return SANE_STATUS_NO_MEM; }
    int m = 0;
    for (ssize_t i = 0; i < n; i++) {
        const usb_eintrag *e = passt(d[i]);
        if (!e) continue;
        char name[32];
        SANE_Device *g = calloc(1, sizeof *g);
        name_bauen(d[i], name, sizeof name);
        if (!g) break;
        g->name = strdup(name);
        g->vendor = "IRIS";
        g->model = strdup(e->vid == IRISCAN_VENDOR && e->pid == IRISCAN_PRO5 ? "IRIScan Pro 5" : "IRIScan compatible");
        g->type = "sheetfed scanner";
        liste[m++] = g;
    }
    if (n >= 0) libusb_free_device_list(d, 1);
    *aus = (const SANE_Device **)liste;
    return SANE_STATUS_GOOD;
}

static SANE_Status status(ir_status r, const ir_sense *x) {
    switch (r) {
    case IR_OK: return SANE_STATUS_GOOD;
    case IR_BELEGT: return SANE_STATUS_DEVICE_BUSY;
    case IR_RECHTE: return SANE_STATUS_ACCESS_DENIED;
    case IR_SPEICHER: return SANE_STATUS_NO_MEM;
    case IR_ABBRUCH: return SANE_STATUS_CANCELLED;
    case IR_SENSE: break;
    default: return SANE_STATUS_IO_ERROR;
    }
    switch (x->code) {
    case SENSE_LEER: return SANE_STATUS_NO_DOCS;
    case SENSE_KLAPPE: return SANE_STATUS_COVER_OPEN;
    case SENSE_STAU: case SENSE_STAU2: case SENSE_DOPPELEINZUG: case SENSE_SEITENENDE_DOPPEL: case SENSE_SCHRAEG:
        return SANE_STATUS_JAMMED;
    }
    if (x->key == 0xb) return SANE_STATUS_CANCELLED;      /* Abbruch am Geraet */
    if (x->key == 2) return SANE_STATUS_DEVICE_BUSY;
    return SANE_STATUS_IO_ERROR;
}

EXPORT SANE_Status sane_open(SANE_String_Const name, SANE_Handle *aus) {
    libusb_device **d = NULL;
    SANE_Status erg = SANE_STATUS_INVAL;
    if (!usb) return SANE_STATUS_INVAL;
    ssize_t n = libusb_get_device_list(usb, &d);
    for (ssize_t i = 0; i < n; i++) {
        const usb_eintrag *e = passt(d[i]);
        char eigen[32];
        if (!e) continue;
        name_bauen(d[i], eigen, sizeof eigen);
        if (name && *name && strcmp(name, eigen)) continue;
        griff *h = calloc(1, sizeof *h);
        if (!h) { erg = SANE_STATUS_NO_MEM; break; }
        ir_status r = scanner_oeffnen(&h->s, d[i], e->kennung, WARTE_MS);
        erg = status(r, &h->s.g.sense);
        if (r) { free(h); break; }
        optionen_bauen(h);
        *aus = h;
        break;
    }
    if (n >= 0) libusb_free_device_list(d, 1);
    return erg;
}

static void seite_fertig(griff *h) {
    free(h->b.daten);
    h->b.daten = NULL;
    h->laeuft = false;
}

EXPORT void sane_close(SANE_Handle p) {
    griff *h = p;
    if (!h) return;
    seite_fertig(h);
    scanner_schliessen(&h->s);
    free(h);
}

EXPORT const SANE_Option_Descriptor *sane_get_option_descriptor(SANE_Handle p, SANE_Int i) {
    griff *h = p;
    return h && i >= 0 && i < O_ENDE ? &h->o[i] : NULL;
}

static SANE_Status zahl_pruefen(const SANE_Option_Descriptor *o, SANE_Word *w, SANE_Int *info) {
    SANE_Word v = *w;
    if (o->type == SANE_TYPE_BOOL) return v == SANE_TRUE || v == SANE_FALSE ? SANE_STATUS_GOOD : SANE_STATUS_INVAL;
    if (o->constraint_type == SANE_CONSTRAINT_RANGE) {
        const SANE_Range *r = o->constraint.range;
        if (v < r->min) v = r->min;
        if (v > r->max) v = r->max;
    } else if (o->constraint_type == SANE_CONSTRAINT_WORD_LIST) {
        const SANE_Word *l = o->constraint.word_list;
        SANE_Word best = l[1];
        for (int i = 1; i <= l[0]; i++) if (llabs((long long)l[i] - v) < llabs((long long)best - v)) best = l[i];
        v = best;
    }
    if (v != *w) *info |= SANE_INFO_INEXACT;
    *w = v;
    return SANE_STATUS_GOOD;
}

EXPORT SANE_Status sane_control_option(SANE_Handle p, SANE_Int i, SANE_Action was, void *wert, SANE_Int *info_aus) {
    griff *h = p;
    SANE_Int info = 0;
    if (info_aus) *info_aus = 0;
    if (!h || i < 0 || i >= O_ENDE) return SANE_STATUS_INVAL;
    SANE_Option_Descriptor *o = &h->o[i];
    if (o->type == SANE_TYPE_GROUP || !SANE_OPTION_IS_ACTIVE(o->cap) || !wert) return SANE_STATUS_INVAL;
    if (h->laeuft) return SANE_STATUS_DEVICE_BUSY;

    if (was == SANE_ACTION_GET_VALUE) {
        if (o->type == SANE_TYPE_STRING) strcpy(wert, o->constraint.string_list[h->w[i]]);
        else *(SANE_Word *)wert = h->w[i];
        return SANE_STATUS_GOOD;
    }
    if (was != SANE_ACTION_SET_VALUE || !SANE_OPTION_IS_SETTABLE(o->cap)) return SANE_STATUS_INVAL;
    if (o->type == SANE_TYPE_STRING) {
        int k = 0;
        while (o->constraint.string_list[k] && strcasecmp(o->constraint.string_list[k], wert)) k++;
        if (!o->constraint.string_list[k]) return SANE_STATUS_INVAL;
        h->w[i] = k;
        info |= SANE_INFO_RELOAD_PARAMS;
        if (i == O_MODUS) {
            if (modus(h) == BILD_SW) h->o[O_SCHWELLE].cap &= ~SANE_CAP_INACTIVE;
            else h->o[O_SCHWELLE].cap |= SANE_CAP_INACTIVE;
            info |= SANE_INFO_RELOAD_OPTIONS;
        }
    } else {
        SANE_Word w = *(SANE_Word *)wert;
        SANE_Status r = zahl_pruefen(o, &w, &info);
        if (r) return r;
        h->w[i] = w;
        *(SANE_Word *)wert = w;
        if (i >= O_DPI && i <= O_LANG) info |= SANE_INFO_RELOAD_PARAMS;
        if (i == O_LANG || (i == O_DPI && h->w[O_LANG])) {
            if (h->w[O_DPI] > 300) h->w[O_LANG] = SANE_FALSE;       /* 600 dpi: nur normale Laenge */
            h->y.max = SANE_FIX(h->w[O_LANG] ? LANG_MM : ist_mm(h->s.f.max_laenge));
            for (int k = O_Y1; k <= O_Y2; k += O_Y2 - O_Y1) if (h->w[k] > h->y.max) h->w[k] = h->y.max;
            info |= SANE_INFO_RELOAD_OPTIONS;
        }
    }
    if (info_aus) *info_aus = info;
    return SANE_STATUS_GOOD;
}

EXPORT SANE_Status sane_get_parameters(SANE_Handle p, SANE_Parameters *q) {
    griff *h = p;
    int b, z, bz;
    if (!h || !q) return SANE_STATUS_INVAL;
    bild_auftrag a = bild_wunsch(h);
    if (h->laeuft) { b = h->b.breite; z = h->b.hoehe; bz = h->b.bytes_je_zeile; }
    else bild_groesse(&a, &b, &z, &bz);
    q->format = a.modus == BILD_FARBE ? SANE_FRAME_RGB : SANE_FRAME_GRAY;
    q->last_frame = SANE_TRUE;
    q->depth = a.modus == BILD_SW ? 1 : 8;
    q->pixels_per_line = b;
    q->lines = z;
    q->bytes_per_line = bz;
    return SANE_STATUS_GOOD;
}

static bool blatt_gleich(const auftrag *a, const auftrag *b) {
    return a->farbe == b->farbe && a->dpi == b->dpi && a->seiten == b->seiten;
}

/* sane_cancel darf aus einem Signal oder anderem Thread kommen, waehrend sane_start oder sane_read laeuft.
 * Dann setzt es nur das Abbruchzeichen; der unterbrochene Aufruf raeumt in verlassen() auf. */
static void aufraeumen(griff *h) {
    seite_fertig(h);
    h->hinten_wartet = false;
    scanner_auftrag_ende(&h->s);
    for (int i = 0; i < 2; i++) rohseite_leeren(&h->s.seite[i]);
    atomic_store(&h->s.abbruch, false);
}
/* Geraet fuer einen Aufruf belegen. Raeumt gerade ein sane_cancel auf, gilt der Aufruf als abgebrochen. */
static SANE_Status betreten(griff *h) {
    if (!atomic_exchange(&h->belegt, true)) return SANE_STATUS_GOOD;
    if (atomic_load(&h->s.abbruch) || atomic_load(&h->bricht_ab)) return SANE_STATUS_CANCELLED;
    return atomic_exchange(&h->belegt, true) ? SANE_STATUS_DEVICE_BUSY : SANE_STATUS_GOOD;   /* eben erst fertig geworden */
}
static SANE_Status verlassen(griff *h, SANE_Status r) {
    for (;;) {
        if (atomic_load(&h->s.abbruch)) { aufraeumen(h); r = SANE_STATUS_CANCELLED; }
        atomic_store(&h->belegt, false);
        /* Kam der Abbruch zwischen Pruefung und Freigabe, sind wir noch einmal zustaendig */
        if (!atomic_load(&h->s.abbruch) || atomic_exchange(&h->belegt, true)) return r;
    }
}

static SANE_Status seite_holen(griff *h) {
    if (h->laeuft) return SANE_STATUS_DEVICE_BUSY;
    auftrag a = scan_wunsch(h);
    bild_auftrag bw = bild_wunsch(h);
    int seite = 0;
    if (a.dpi > 300 && a.laenge > h->s.f.max_laenge) return SANE_STATUS_INVAL;
    if (bw.breite <= 0 || bw.hoehe <= 0) return SANE_STATUS_INVAL;
    if (h->hinten_wartet && blatt_gleich(&h->blatt, &a)) {
        seite = 1;
        h->hinten_wartet = false;
    } else {
        h->hinten_wartet = false;
        ir_status r = scanner_blatt(&h->s, &a);
        if (r) return status(r, &h->s.g.sense);
        h->blatt = a;
        h->hinten_wartet = a.seiten == SEITE_DUPLEX;
    }
    int r = bild_umwandeln(&h->s.seite[seite], &bw, &h->b);
    rohseite_leeren(&h->s.seite[seite]);
    if (r) {
        /* Auch die Rueckseite verwerfen, sonst kaeme sie beim naechsten sane_start als neue Seite */
        h->hinten_wartet = false;
        rohseite_leeren(&h->s.seite[1]);
    }
    if (r) return r == -2 ? SANE_STATUS_NO_MEM : SANE_STATUS_IO_ERROR;
    h->gelesen = 0;
    h->laeuft = true;
    return SANE_STATUS_GOOD;
}

EXPORT SANE_Status sane_start(SANE_Handle p) {
    griff *h = p;
    if (!h) return SANE_STATUS_INVAL;
    SANE_Status r = betreten(h);
    if (r) return r;
    return verlassen(h, seite_holen(h));
}

static SANE_Status stueck_lesen(griff *h, SANE_Byte *ziel, SANE_Int max, SANE_Int *n) {
    if (!h->laeuft) return SANE_STATUS_CANCELLED;
    size_t rest = (size_t)h->b.hoehe * (size_t)h->b.bytes_je_zeile - h->gelesen;
    if (!rest) { seite_fertig(h); return SANE_STATUS_EOF; }
    if (rest > (size_t)max) rest = (size_t)max;
    memcpy(ziel, h->b.daten + h->gelesen, rest);
    h->gelesen += rest;
    *n = (SANE_Int)rest;
    return SANE_STATUS_GOOD;
}

EXPORT SANE_Status sane_read(SANE_Handle p, SANE_Byte *ziel, SANE_Int max, SANE_Int *n) {
    griff *h = p;
    if (n) *n = 0;
    if (!h || !n || !ziel || max < 0) return SANE_STATUS_INVAL;
    SANE_Status r = betreten(h);
    if (r) return r;
    r = verlassen(h, stueck_lesen(h, ziel, max, n));
    if (r) *n = 0;
    return r;
}

EXPORT void sane_cancel(SANE_Handle p) {
    griff *h = p;
    if (!h) return;
    atomic_store(&h->s.abbruch, true);
    if (atomic_exchange(&h->belegt, true)) return;
    atomic_store(&h->bricht_ab, true);
    verlassen(h, SANE_STATUS_CANCELLED);
    atomic_store(&h->bricht_ab, false);
}

EXPORT SANE_Status sane_set_io_mode(SANE_Handle p, SANE_Bool nicht_blockierend) {
    griff *h = p;
    if (!h || !h->laeuft) return SANE_STATUS_INVAL;
    return nicht_blockierend ? SANE_STATUS_UNSUPPORTED : SANE_STATUS_GOOD;
}
EXPORT SANE_Status sane_get_select_fd(SANE_Handle p, SANE_Int *fd) {
    (void)p;
    (void)fd;
    return SANE_STATUS_UNSUPPORTED;
}
EXPORT SANE_String_Const sane_strstatus(SANE_Status s) {
    (void)s;
    return "iriscan";
}
