/* USB-Protokoll des IRIScan Pro 5 (Avision-Baureihe AD215).
 * Beschreibung mit Fundstellen: docs/protocol.md
 * Copyright (C) 2026 ToastKiste21
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef IRISCAN_PROTOKOLL_H
#define IRISCAN_PROTOKOLL_H

#include <libusb.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define IRISCAN_VENDOR  0x0a38
#define IRISCAN_PRO5    0x0163
#define KENNUNG_IRIS    0x2200   /* uebergibt das IRIS-Programm an den Treiber */
#define KENNUNG_AVISION 0xeaa9   /* dasselbe bei Avisions Linux-Treiber */

typedef enum {
    IR_OK = 0,
    IR_USB,            /* Uebertragung gescheitert */
    IR_WEG,            /* Geraet abgezogen */
    IR_BELEGT,         /* von anderem Programm belegt */
    IR_RECHTE,         /* keine Zugriffsrechte */
    IR_PROTOKOLL,      /* unerwartete Antwort */
    IR_SENSE,          /* Geraet meldet etwas, Einzelheiten in ir_sense */
    IR_SPEICHER,
    IR_ABBRUCH
} ir_status;

typedef struct {
    uint8_t  key;
    uint16_t code;           /* ASC << 8 | ASCQ */
    uint32_t gueltig;        /* gueltige Bytes im letzten Block */
    uint32_t breite, hoehe;  /* Pixel, Zeilen */
    uint32_t groesse;        /* Bytes der Seite */
    uint16_t dri;            /* JPEG-Restart-Intervall */
    uint32_t zeile;          /* Bytes je Zeile (entpackt) */
} ir_sense;

/* Meldungen im Feld ir_sense.code */
enum {
    SENSE_STAU = 0x8001, SENSE_KLAPPE = 0x8002, SENSE_LEER = 0x8003, SENSE_SEITENENDE = 0x8004,
    SENSE_DOPPELEINZUG = 0x8005, SENSE_STAU2 = 0x8009, SENSE_SEITENENDE_DOPPEL = 0x8016,
    SENSE_SCHRAEG = 0x801c, SENSE_LEERSEITE = 0x8021, SENSE_SEITE_VORN_ENDE = 0x8022,
    SENSE_STAPELENDE = 0x8026
};

typedef struct {
    char     hersteller[33], modell[33], firmware[33];
    uint32_t max_breite, max_laenge;   /* Einzug, 1/300 Zoll */
    uint32_t min_breite, min_laenge;
    uint16_t dpi_optisch;
    bool     duplex, jpeg_farbe, jpeg_grau, farbe, grau, ultraschall, tasten_per_abfrage;
} ir_faehigkeiten;

typedef struct {
    libusb_device_handle *usb;
    uint16_t kennung;
    uint8_t  ep_ein, ep_aus, ep_ereignis;
    ir_sense sense;
} ir_geraet;

typedef struct {
    uint8_t zustand;      /* 0 = nichts gedrueckt */
    uint8_t taste[5];
    uint8_t funktion;     /* am Geraet gewaehlte Funktionsnummer */
    uint8_t roh[8];
    bool    gedrueckt;    /* irgendein Byte belegt */
} ir_taste;

void ir_debug_init(void);
void ir_debug(int stufe, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
const char *ir_text(ir_status s);

/* warte_ms: so lange auf Freigabe durch ein anderes Programm warten */
ir_status ir_oeffnen(ir_geraet *g, libusb_device *dev, uint16_t kennung, int warte_ms);
void      ir_schliessen(ir_geraet *g);
ir_status ir_uebernehmen(ir_geraet *g, int warte_ms);   /* Schnittstelle belegen */
void      ir_freigeben(ir_geraet *g);

ir_status ir_inquiry(ir_geraet *g, ir_faehigkeiten *f);
ir_status ir_papier(ir_geraet *g, bool *vorhanden);
ir_status ir_auftrag_beginnen(ir_geraet *g);
ir_status ir_auftrag_beenden(ir_geraet *g);
ir_status ir_blatt_starten(ir_geraet *g);
ir_status ir_blatt_beenden(ir_geraet *g);
ir_status ir_fenster(ir_geraet *g, uint8_t fenster[96]);
ir_status ir_lesen(ir_geraet *g, uint16_t art, uint8_t *daten, uint32_t laenge);
ir_status ir_senden(ir_geraet *g, uint16_t art, uint8_t *daten, uint32_t laenge);
/* Taste abfragen; ohne Tastendruck IR_OK und !gedrueckt */
ir_status ir_taste_lesen(ir_geraet *g, bool per_abfrage, ir_taste *t, unsigned warte_ms);

static inline uint16_t be16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static inline uint32_t be24(const uint8_t *p) { return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2]; }
static inline uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | be24(p + 1); }
static inline void setze16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static inline void setze32(uint8_t *p, uint32_t v) { setze16(p, v >> 16); setze16(p + 2, v); }

#endif
