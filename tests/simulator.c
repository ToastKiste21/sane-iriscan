/* Simulierter IRIScan Pro 5: ersetzt libusb-1.0 (LD_PRELOAD oder Bibliothekspfad).
 *
 * Verhalten nach docs/protocol.md. Dient dazu, den Originaltreiber (AD215-Modul)
 * und das eigene Backend gegen dasselbe Geraet laufen zu lassen und ihre
 * Befehlsfolgen zu vergleichen. Ersetzt keinen Test am echten Scanner.
 *
 * Umgebung: SIM_PROTOKOLL Datei fuer den Mitschnitt      SIM_ID vid:pid (hex)
 *           SIM_BLAETTER Blattzahl im Einzug (1)          SIM_KALIB 1 = Kalibrierung noetig
 *           SIM_LAENGE Blattlaenge in 1/300 Zoll (3508)   SIM_KEIN_JPEG 1 = nur Rohdaten
 *           SIM_FEHLER stau|doppel|klappe|abziehen|abbruch:<Blatt>
 *           SIM_TASTE Hex-Bytes, die einmal als Tastendruck kommen
 *           SIM_DRI Restart-Intervall in MCU (ohne Angabe: eine MCU-Zeile, 0 = keine Marker)
 *           SIM_DUPLEX Uebertragungsart 7 (Standard), 0 oder 6
 *           SIM_INQUIRY Inquiry-Bytes ueberschreiben, z. B. 5c=ff,58=20
 *           SIM_DRI_FALSCH n = falsches Restart-Intervall melden
 *           SIM_GROESSE_FEHLT 1 = Seitenende ohne Breite und Hoehe melden
 *           SIM_DEFEKT p = 300 Byte der ersten Vorderseite bei p Prozent der Daten zerstoeren
 *           SIM_ENDE_MS n = Blatt-/Auftragsende dauert n Millisekunden
 *           SIM_NACHLEGEN n = n Blaetter, sobald der Einzug nach einem Blatt als leer gemeldet wurde
 *           SIM_KENNUNG_EGAL 1 = Befehle mit fremder Kennung annehmen, mit eigener antworten
 *           SIM_BELEGT n = die ersten n claim-Aufrufe melden belegt
 * Copyright (C) 2026 ToastKiste21
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include <libusb-1.0/libusb.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <jpeglib.h>

/* Kennung: IRIS 0x2200, Avision-Linux-Programm 0xEAA9 */
static unsigned kennung(void) { static unsigned k; if (!k) { const char *e = getenv("SIM_KENNUNG"); k = e ? strtoul(e, 0, 16) : 0x2200; } return k; }
#define K0 (uint8_t)(kennung() >> 8)
#define K1 (uint8_t)kennung()

struct libusb_device { int ref; };
struct libusb_device_handle { struct libusb_device *dev; };
static struct libusb_device geraet;
static struct libusb_device_handle griff = { &geraet };
static struct libusb_context { int x; } kontext;
static pthread_mutex_t riegel = PTHREAD_MUTEX_INITIALIZER;

static uint8_t cdb[12];          /* laufender Befehl */
static enum { RUHE, DATEN_AUS, DATEN_EIN, STATUS } phase = RUHE;
static uint8_t antwort[1 << 20];
static size_t antwort_len, antwort_pos;
static uint8_t status_wert;
static struct { uint8_t key, asc, ascq; uint32_t gueltig, breite, hoehe, groesse, modus, dri, zeile; } sense;

static uint8_t fenster[96];
static int fenster_da, im_auftrag, blatt_nr, blaetter = -1, weg;
static uint8_t quant[128];
static int quant_da, gamma_da;
static struct { uint8_t *d; size_t n, pos; int fertig; uint32_t b, h, dri; } seite[2];
static int n_seiten, dran, seite_aktiv;
static int kalib_gesendet;

static const char *env(const char *n, const char *d) { const char *v = getenv(n); return v && *v ? v : d; }
static void proto(const char *f, ...) {
    static FILE *fp; static int versucht;
    if (!versucht) { versucht = 1; const char *p = getenv("SIM_PROTOKOLL"); if (p) fp = fopen(p, "a"); }
    if (!fp) return;
    va_list a; va_start(a, f); vfprintf(fp, f, a); va_end(a); fflush(fp);
}
static void hex(const char *t, const uint8_t *d, size_t n) {
    proto("%s[%zu]", t, n);
    for (size_t i = 0; i < n && i < 160; i++) proto(" %02x", d[i]);
    proto(n > 160 ? " ...\n" : "\n");
}
static uint32_t g32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint32_t g24(const uint8_t *p) { return p[0] << 16 | p[1] << 8 | p[2]; }
static uint16_t g16(const uint8_t *p) { return p[0] << 8 | p[1]; }
static void s16(uint8_t *p, unsigned v) { p[0] = v >> 8; p[1] = v; }
static void s24(uint8_t *p, unsigned v) { p[0] = v >> 16; s16(p + 1, v); }
static void s32(uint8_t *p, uint32_t v) { s16(p, v >> 16); s16(p + 2, v); }

static int fehler(const char *art, int blatt) {
    const char *f = getenv("SIM_FEHLER"); size_t n = strlen(art);
    return f && !strncmp(f, art, n) && f[n] == ':' && atoi(f + n + 1) == blatt;
}
static void setze_sense(uint8_t key, unsigned code) {
    memset(&sense, 0, sizeof sense); sense.key = key; sense.asc = code >> 8; sense.ascq = code; status_wert = 2;
}

/* Inquiry Version 2; Offsets nach Inquiry2ToScannerDeviceAbility200 */
static void inquiry(uint8_t *a, size_t *n) {
    static const char hersteller[] = "IRIS", modell[] = "IRIScan Pro 5", fw[] = "1.15";
    memset(a, 0, 0xBD);
    a[0] = K0; a[1] = K1; a[2] = 2; s16(a + 3, 0xBD);
    unsigned p = 0x90;
    s16(a + 8, p);  memcpy(a + p, hersteller, sizeof hersteller); p += sizeof hersteller;
    s16(a + 10, p); memcpy(a + p, modell, sizeof modell); p += sizeof modell;
    s16(a + 12, p); memcpy(a + p, fw, sizeof fw); p += sizeof fw;
    s16(a + 16, 300);
    s24(a + 24, 2592); s24(a + 27, 4200);            /* Einzug max. */
    s16(a + 40, 591); s16(a + 42, 591);              /* Einzug min. */
    int jpeg = !getenv("SIM_KEIN_JPEG");
    s24(a + 51, 0x000117 | (jpeg ? 0x011000 : 0));  /* Bildarten: Bits nach CheckScanParameter */
    s16(a + 54, strtoul(env("SIM_GERAETETYP", "0x44"), 0, 0));
    s16(a + 56, strtoul(env("SIM_METHODEN", "0xffff"), 0, 0));
    s16(a + 58, 600); s16(a + 60, 600);
    a[70] = 32; a[71] = 4; a[72] = 4; a[73] = 32; a[74] = 32; a[75] = 8;
    a[76] = 9; a[77] = 1; a[0x59] = strtoul(env("SIM_BITS59", "0x10"), 0, 0);
    s16(a + 94, 75);
    { const char *z = getenv("SIM_INQUIRY"); unsigned o, w; int l;       /* "5c=ff,58=20": Bytes ueberschreiben */
      while (z && sscanf(z, "%x=%x%n", &o, &w, &l) == 2) { if (o < 0xBD) a[o] = w; z += l; if (*z == ',') z++; } }
    *n = 0xBD;
}

/* Testbild: vorn und hinten unterscheidbar, asymmetrisch in x, y und Farbkanal */
static void pixel(int hinten, uint32_t x, uint32_t y, uint32_t b, uint32_t h, uint8_t *c) {
    c[0] = x * 255 / (b ? b : 1); c[1] = y * 255 / (h ? h : 1); c[2] = hinten ? 220 : 40;
    if (x < b / 8 && y < h / 8) { c[0] = hinten ? 0 : 255; c[1] = hinten ? 255 : 0; c[2] = 0; }
}
static void erzeuge(int i, int hinten) {
    uint32_t b = g32(fenster + 0x1b), h = g32(fenster + 0x1f), yres = g16(fenster + 0x19);
    uint32_t blatt = (uint32_t)atoi(env("SIM_LAENGE", "3508"));
    uint32_t hb = (uint64_t)blatt * yres / 300;
    if (h == 0 || h > hb) h = hb;
    int bits = g32(fenster + 0x1b) ? (int)((uint64_t)g32(fenster + 0x23) * 8 / b) : 8;
    int farbe = bits >= 24, komp = fenster[0x2d];
    uint8_t c[3];
    if (komp >= 3 && komp <= 4) {
        struct jpeg_compress_struct k; struct jpeg_error_mgr e; unsigned char *m = 0; unsigned long mn = 0;
        h = (h + 7) / 8 * 8;
        k.err = jpeg_std_error(&e); jpeg_create_compress(&k); jpeg_mem_dest(&k, &m, &mn);
        k.image_width = b; k.image_height = h; k.input_components = farbe ? 3 : 1;
        k.in_color_space = farbe ? JCS_RGB : JCS_GRAYSCALE; jpeg_set_defaults(&k);
        for (int t = 0; t < (farbe ? 2 : 1); t++) {        /* Tabellen vom Host, zeilenweise (nicht im Zickzack) */
            unsigned int q[64];
            for (int j = 0; j < 64; j++) { int v = quant_da ? quant[t * 64 + j] : 16; q[j] = v ? v : 1; }
            jpeg_add_quant_table(&k, t, q, 100, TRUE);
        }
        if (farbe) { k.comp_info[0].h_samp_factor = 2; k.comp_info[0].v_samp_factor = 1; }
        k.restart_interval = getenv("SIM_DRI") ? atoi(getenv("SIM_DRI")) : (int)((b + (farbe ? 15 : 7)) / (farbe ? 16 : 8));
        seite[i].dri = getenv("SIM_DRI_FEHLT") ? 0 : getenv("SIM_DRI_FALSCH") ? atoi(getenv("SIM_DRI_FALSCH")) : k.restart_interval;
        jpeg_start_compress(&k, TRUE);
        uint8_t *z = malloc(b * 3);
        for (uint32_t y = 0; y < h; y++) {
            for (uint32_t x = 0; x < b; x++) { pixel(hinten, x, y, b, h, c); if (farbe) memcpy(z + 3 * x, c, 3); else z[x] = (c[0] + c[1] + c[2]) / 3; }
            JSAMPROW r = z; jpeg_write_scanlines(&k, &r, 1);
        }
        jpeg_finish_compress(&k); jpeg_destroy_compress(&k); free(z);
        size_t p = 2;                                    /* Kopf bis hinter SOS entfernen */
        while (m[p + 1] != 0xDA) p += 2 + g16(m + p + 2);
        p += 2 + g16(m + p + 2);
        seite[i].n = mn - p; seite[i].d = malloc(seite[i].n); memcpy(seite[i].d, m + p, seite[i].n); free(m);
    } else {
        uint32_t z = farbe ? b * 3 : bits == 8 ? b : b / 8;
        seite[i].n = (size_t)z * h; seite[i].d = calloc(1, seite[i].n);
        for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < b; x++) {
            uint8_t *o = seite[i].d + (size_t)y * z; pixel(hinten, x, y, b, h, c); int g = (c[0] + c[1] + c[2]) / 3;
            if (farbe) memcpy(o + 3 * x, c, 3); else if (bits == 8) o[x] = g; else if (g < 128) o[x / 8] |= 0x80 >> (x & 7);
        }
    }
    seite[i].b = b; seite[i].h = h; seite[i].pos = 0; seite[i].fertig = 0;
    if (getenv("SIM_DEFEKT") && i == 0 && blatt_nr == 1) {
        size_t p = seite[i].n / 100 * atoi(getenv("SIM_DEFEKT")); uint32_t w = 12345;
        for (size_t k = p; k < p + 300 && k < seite[i].n; k++) { w = w * 1103515245u + 12345u; seite[i].d[k] = (w >> 16) % 255; }
    }
}
static void seiten_weg(void) { for (int i = 0; i < 2; i++) { free(seite[i].d); memset(&seite[i], 0, sizeof seite[i]); } seite_aktiv = 0; }

static void lies(uint32_t len) {
    unsigned dtc = g16(cdb + 3);
    memset(antwort, 0, len); antwort_len = len;
    if (dtc != 0) { antwort[0] = K0; antwort[1] = K1; antwort[2] = 1; }
    switch (dtc) {
    case 0x00: {
        if (!seite_aktiv) { setze_sense(5, 0x2C02); return; }
        if (fehler("stau", blatt_nr) && seite[0].pos) { setze_sense(3, 0x8001); seiten_weg(); return; }
        if (fehler("doppel", blatt_nr) && seite[0].pos) { setze_sense(3, 0x8005); seiten_weg(); return; }
        if (fehler("abbruch", blatt_nr) && seite[0].pos) { setze_sense(0xb, 0x8007); seiten_weg(); return; }
        if (fehler("abziehen", blatt_nr) && seite[0].pos) { weg = 1; return; }
        int s = dran; size_t rest = seite[s].n - seite[s].pos, nimm = rest < len ? rest : len;
        memcpy(antwort, seite[s].d + seite[s].pos, nimm); seite[s].pos += nimm;
        if (nimm == rest) {
            int modus6 = n_seiten == 2 && atoi(env("SIM_DUPLEX", "7")) == 6;
            setze_sense(0, modus6 && s == 0 ? 0x8022 : 0x8004); sense.gueltig = nimm; sense.breite = seite[s].b; sense.hoehe = seite[s].h;
            sense.groesse = seite[s].n; sense.dri = seite[s].dri; sense.zeile = g32(fenster + 0x23); seite[s].fertig = 1;
            if (getenv("SIM_GROESSE_FEHLT")) sense.breite = sense.hoehe = 0;
            sense.modus = fenster[0x2d] ? (fenster[0x28] | fenster[0x29] | fenster[0x2a] ? 0x4000004 : 4) : 0;
        }
        /* Modus 7/0: Bloecke abwechselnd vorn/hinten; Modus 6: erst ganz vorn, dann ganz hinten */
        if (n_seiten == 2 && !seite[1 - s].fertig && (atoi(env("SIM_DUPLEX", "7")) != 6 || seite[s].fertig)) dran = 1 - s;
        break; }
    case 0x60:
        s16(antwort + 4, 5184); antwort[6] = 1; antwort[7] = 24; antwort[8] = getenv("SIM_KALIB") ? 1 : 3; antwort[9] = 0;
        for (int i = 0; i < 3; i++) { s16(antwort + 0xd + 2 * i, 230); s16(antwort + 0x13 + 2 * i, 0); }
        break;
    case 0x69: antwort[2] = 2; antwort[3] = 1; antwort[4] = 0; break;   /* Zaehlerstaende, 256 Byte */
    case 0xA0: antwort[4] = 1; break;                 /* bereit */
    case 0xB2: antwort[4] = atoi(env("SIM_DUPLEX", "7")); break;
    case 0xA1: {                                      /* Taste per Abfrage; nur einmal melden */
        static int gegeben; const char *t = getenv("SIM_TASTE"); unsigned b;
        for (int i = 4; t && !gegeben && i < 11 && sscanf(t, "%2x", &b) == 1; i++) { antwort[i] = b; t += 2; while (*t == ' ') t++; }
        gegeben = 1; break; }
    }
}
static void schreibe(const uint8_t *d, size_t n) {
    if (cdb[0] == 0xE4) {
        if (n != 96 || d[0] != K0 || d[1] != K1 || d[2] != 2 || g16(d + 3) != 0x60 || g16(d + 5) != 300
            || !g32(d + 0x1b) || !g16(d + 0x17)) { setze_sense(5, 0x2600); return; }
        memcpy(fenster, d, 96); fenster_da = 1; return;
    }
    if (cdb[0] == 0xAA) {
        unsigned dtc = g16(cdb + 3);
        if (dtc == 0x8B && n == 0x84) { memcpy(quant, d + 4, 128); quant_da = 1; }
        if (dtc == 0x81) gamma_da++;
        if (dtc == 0x82) kalib_gesendet = 1;
    }
}
static void belege(int art) {
    if (art == 2) { im_auftrag = 1; return; }
    if (art == 0) {
        if (!fenster_da) { setze_sense(5, 0x2C02); return; }
        if (fehler("klappe", blatt_nr + 1)) { setze_sense(2, 0x8002); return; }
        if (blaetter <= 0) { setze_sense(2, 0x8003); return; }
        blaetter--; blatt_nr++; seiten_weg();
        n_seiten = g16(fenster + 0x2b) == 4 ? 2 : 1; dran = 0;
        int nur_hinten = g16(fenster + 0x2b) == 5;
        erzeuge(0, nur_hinten); if (n_seiten == 2) erzeuge(1, 1);
        seite_aktiv = 1;
    }
}

/* ---- libusb-Schnittstelle ---- */
int libusb_init(libusb_context **c) { if (c) *c = &kontext; if (blaetter < 0) blaetter = atoi(env("SIM_BLAETTER", "1")); return 0; }
#if defined(LIBUSB_API_VERSION) && LIBUSB_API_VERSION >= 0x0100010A
int libusb_init_context(libusb_context **c, const struct libusb_init_option o[], int n) { (void)o; (void)n; return libusb_init(c); }
#endif
void libusb_exit(libusb_context *c) { (void)c; }
#undef libusb_set_debug
void libusb_set_debug(libusb_context *c, int l) { (void)c; (void)l; }
int LIBUSB_CALLV libusb_set_option(libusb_context *c, enum libusb_option o, ...) { (void)c; (void)o; return 0; }
ssize_t libusb_get_device_list(libusb_context *c, libusb_device ***l) {
    (void)c; if (blaetter < 0) libusb_init(0);
    *l = calloc(2, sizeof **l); if (weg || getenv("SIM_KEIN_GERAET")) return 0; (*l)[0] = &geraet; return 1; }
void libusb_free_device_list(libusb_device **l, int u) { (void)u; free(l); }
libusb_device *libusb_ref_device(libusb_device *d) { return d; }
void libusb_unref_device(libusb_device *d) { (void)d; }
uint8_t libusb_get_bus_number(libusb_device *d) { (void)d; return 1; }
uint8_t libusb_get_device_address(libusb_device *d) { (void)d; return 6; }
libusb_device *libusb_get_device(libusb_device_handle *h) { return h->dev; }
int libusb_get_device_descriptor(libusb_device *d, struct libusb_device_descriptor *e) {
    (void)d; unsigned v = 0x0a38, p = 0x0163; sscanf(env("SIM_ID", "0a38:0163"), "%x:%x", &v, &p);
    memset(e, 0, sizeof *e); e->bLength = 18; e->bDescriptorType = 1; e->bcdUSB = 0x200;
    e->bDeviceClass = e->bDeviceSubClass = e->bDeviceProtocol = 255; e->bMaxPacketSize0 = 64;
    e->idVendor = v; e->idProduct = p; e->bcdDevice = 0x115; e->iManufacturer = 1; e->iProduct = 2; e->bNumConfigurations = 1; return 0; }
int libusb_get_config_descriptor(libusb_device *d, uint8_t i, struct libusb_config_descriptor **r) {
    (void)d; (void)i;
    static struct libusb_endpoint_descriptor ep[3] = {
        { .bLength = 7, .bDescriptorType = 5, .bEndpointAddress = 0x81, .bmAttributes = 2, .wMaxPacketSize = 512 },
        { .bLength = 7, .bDescriptorType = 5, .bEndpointAddress = 0x02, .bmAttributes = 2, .wMaxPacketSize = 512 },
        { .bLength = 7, .bDescriptorType = 5, .bEndpointAddress = 0x83, .bmAttributes = 3, .wMaxPacketSize = 8, .bInterval = 8 } };
    static struct libusb_interface_descriptor id = { .bLength = 9, .bDescriptorType = 4, .bNumEndpoints = 3,
        .bInterfaceClass = 255, .bInterfaceSubClass = 255, .bInterfaceProtocol = 255, .endpoint = ep };
    static struct libusb_interface in = { &id, 1 };
    static struct libusb_config_descriptor k = { .bLength = 9, .bDescriptorType = 2, .bNumInterfaces = 1, .bConfigurationValue = 1,
        .bmAttributes = 0xc0, .MaxPower = 50, .interface = &in };
    *r = &k; return 0; }
int libusb_get_active_config_descriptor(libusb_device *d, struct libusb_config_descriptor **r) { return libusb_get_config_descriptor(d, 0, r); }
void libusb_free_config_descriptor(struct libusb_config_descriptor *k) { (void)k; }
int libusb_get_string_descriptor_ascii(libusb_device_handle *h, uint8_t i, unsigned char *d, int n) {
    (void)h; return snprintf((char *)d, n, "%s", i == 1 ? "IRIS" : "IRIScan Pro 5"); }
int libusb_open(libusb_device *d, libusb_device_handle **h) { (void)d; if (weg) return LIBUSB_ERROR_NO_DEVICE; *h = &griff; return 0; }
libusb_device_handle *libusb_open_device_with_vid_pid(libusb_context *c, uint16_t v, uint16_t p) { (void)c; (void)v; (void)p; return &griff; }
void libusb_close(libusb_device_handle *h) { (void)h; }
int libusb_get_configuration(libusb_device_handle *h, int *k) { (void)h; *k = 1; return 0; }
int libusb_set_configuration(libusb_device_handle *h, int k) { (void)h; (void)k; return 0; }
int libusb_claim_interface(libusb_device_handle *h, int i) { (void)h; (void)i;
    static int n; return n++ < atoi(env("SIM_BELEGT", "0")) ? LIBUSB_ERROR_BUSY : 0; }
int libusb_release_interface(libusb_device_handle *h, int i) { (void)h; (void)i; return 0; }
int libusb_set_interface_alt_setting(libusb_device_handle *h, int i, int a) { (void)h; (void)i; (void)a; return 0; }
int libusb_clear_halt(libusb_device_handle *h, unsigned char e) { (void)h; (void)e; return 0; }   /* verwirft bereits anstehende Daten nicht */
int libusb_reset_device(libusb_device_handle *h) { (void)h; phase = RUHE; return 0; }
int libusb_kernel_driver_active(libusb_device_handle *h, int i) { (void)h; (void)i; return 0; }
int libusb_detach_kernel_driver(libusb_device_handle *h, int i) { (void)h; (void)i; return LIBUSB_ERROR_NOT_FOUND; }
int libusb_set_auto_detach_kernel_driver(libusb_device_handle *h, int e) { (void)h; (void)e; return LIBUSB_ERROR_NOT_SUPPORTED; }
const char *LIBUSB_CALL libusb_error_name(int e) { return e == LIBUSB_ERROR_NO_DEVICE ? "NO_DEVICE" : e == LIBUSB_ERROR_BUSY ? "BUSY" : e ? "SIM" : "OK"; }
const char *LIBUSB_CALL libusb_strerror(int e) { return libusb_error_name(e); }

int libusb_control_transfer(libusb_device_handle *h, uint8_t rt, uint8_t rq, uint16_t v, uint16_t i, unsigned char *d, uint16_t n, unsigned t) {
    (void)h; (void)t; pthread_mutex_lock(&riegel); int r = n;
    if (weg) r = LIBUSB_ERROR_NO_DEVICE;
    else if (rt != 0x40 || rq != 4 || v || i || n != 12 || ((d[1] != K0 || d[2] != K1) && !getenv("SIM_KENNUNG_EGAL"))) { proto("UNGUELTIGER CONTROL %02x %02x %u\n", rt, rq, n); r = LIBUSB_ERROR_PIPE; }
    else {
        if (phase != RUHE) proto("PHASENFEHLER vor Befehl (%d)\n", phase);
        memcpy(cdb, d, 12); hex("CMD ", d, 12); status_wert = 0; antwort_pos = antwort_len = 0;
        uint32_t len = cdb[0] == 0xE4 ? g24(cdb + 6) + g24(cdb + 8) * 0 : g32(cdb + 7);
        if (len > sizeof antwort) len = sizeof antwort;
        switch (cdb[0]) {
        case 0xE2: { size_t k; uint8_t a[0xBD]; inquiry(a, &k); uint32_t w = g16(cdb + 9); if (w > k) w = k; memcpy(antwort, a, w); antwort_len = w; phase = DATEN_EIN; break; }
        case 0xE3: { uint8_t *a = antwort; memset(a, 0, 0x2c); a[0] = K0; a[1] = K1; a[2] = 1; a[3] = 0x2c; a[4] = 0x70; a[5] = sense.key; a[7] = sense.asc; a[8] = sense.ascq;
            s32(a + 9, sense.gueltig); s32(a + 0x13, sense.breite); s32(a + 0x17, sense.hoehe); s32(a + 0x1b, sense.groesse); s32(a + 0x25, sense.modus); s16(a + 0x1f, sense.dri); s32(a + 0x21, sense.zeile);
            memset(&sense, 0, sizeof sense); antwort_len = 0x2c; phase = DATEN_EIN; break; }
        case 0xE8: memset(antwort, 0, 5); antwort[0] = K0; antwort[1] = K1; antwort[2] = 1; antwort[3] = 5; antwort[4] = blaetter > 0; antwort_len = 5;
            { static int nachgelegt; const char *z = getenv("SIM_NACHLEGEN"); if (z && !nachgelegt && blatt_nr && blaetter <= 0) { nachgelegt = 1; blaetter = atoi(z); } }
            phase = cdb[9] == 2 ? DATEN_AUS : DATEN_EIN; break;
        case 0xE4: case 0xAA: phase = DATEN_AUS; break;
        case 0xE6: belege(cdb[11]); phase = STATUS; break;
        case 0xE7: usleep(atoi(env("SIM_ENDE_MS", "0")) * 1000); if (cdb[11] == 2) im_auftrag = 0; seiten_weg(); phase = STATUS; break;
        case 0xA8: lies(len); phase = antwort_len ? DATEN_EIN : STATUS; break;
        default: setze_sense(5, 0x2000); phase = STATUS;
        }
        if (weg) r = LIBUSB_ERROR_NO_DEVICE;
    }
    pthread_mutex_unlock(&riegel); return r;
}
int libusb_bulk_transfer(libusb_device_handle *h, unsigned char e, unsigned char *d, int n, int *g, unsigned t) {
    (void)h; (void)t; pthread_mutex_lock(&riegel); int r = 0, k = 0;
    if (weg) r = LIBUSB_ERROR_NO_DEVICE;
    else if (e == 0x02) { if (phase != DATEN_AUS) { proto("PHASENFEHLER OUT\n"); r = LIBUSB_ERROR_TIMEOUT; }
        else { hex(" OUT", d, n); schreibe(d, n); k = n; phase = STATUS; } }
    else if (phase == DATEN_EIN) {
        size_t rest = antwort_len - antwort_pos; k = (size_t)n < rest ? n : (int)rest; memcpy(d, antwort + antwort_pos, k); antwort_pos += k;
        if (g16(cdb + 3) || cdb[0] != 0xA8) hex("  IN", d, k); else proto("  BILD[%d]\n", k);
        if (antwort_pos == antwort_len) phase = STATUS; }
    else if (phase == STATUS) { if (n < 3) r = LIBUSB_ERROR_OVERFLOW; else { d[0] = K0; d[1] = K1; d[2] = status_wert; k = 3; phase = RUHE; if (status_wert) proto("  STATUS %02x sense %02x%02x\n", status_wert, sense.asc, sense.ascq); } }
    else { if (t >= 1000) proto("PHASENFEHLER IN\n");      /* kurze Frist: absichtliches Leerlesen */ r = LIBUSB_ERROR_TIMEOUT; }
    if (g) *g = k;
    pthread_mutex_unlock(&riegel); return r;
}
int libusb_interrupt_transfer(libusb_device_handle *h, unsigned char e, unsigned char *d, int n, int *g, unsigned t) {
    (void)h; (void)e; static int gegeben; const char *s = getenv("SIM_TASTE"); if (g) *g = 0;
    if (weg) return LIBUSB_ERROR_NO_DEVICE;
    if (!s || gegeben) { usleep((t > 200 ? 200 : t) * 1000); return LIBUSB_ERROR_TIMEOUT; }
    gegeben = 1; int k = 0; unsigned b; while (k < n && sscanf(s, "%2x", &b) == 1) { d[k++] = b; s += 2; while (*s == ' ') s++; }
    if (g) *g = k;
    return 0; }
