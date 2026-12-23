/* JPEG-Teil: Tabellen fuer das Geraet, Dekodieren, Zuschnitt, Skalierung.
 * Copyright (C) 2026 ToastKiste21
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef IRISCAN_BILD_H
#define IRISCAN_BILD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum { BILD_FARBE, BILD_GRAU, BILD_SW } bild_modus;

typedef struct {               /* Rohseite, wie sie vom Geraet kommt */
    uint8_t *daten;
    size_t   n, platz;
    uint32_t breite, hoehe;    /* Pixel, Zeilen in Geraeteaufloesung */
    uint32_t dri;
    bool     groesse_bekannt;  /* sonst sind breite/hoehe das Fenster; das Papier endet mit den Daten */
    bool     farbe, jpeg;
    uint8_t  quant[128];
} rohseite;

typedef struct {
    bild_modus modus;
    unsigned dpi, geraet_x, geraet_y;             /* gewuenschte / gelieferte Aufloesung */
    double   links, oben, breite, hoehe;          /* Ausschnitt in Zoll */
    int      helligkeit, kontrast;                /* -100..100 */
    int      schwelle;                            /* 0..255 */
} bild_auftrag;

typedef struct {
    uint8_t *daten;
    int breite, hoehe, bytes_je_zeile;
} bild;

/* 2 x 64 Werte, zeilenweise; Leuchtdichte, dann Farbe */
void bild_quant(uint8_t tabelle[128], int qualitaet);
/* Ausgabegroesse ohne Bilddaten */
void bild_groesse(const bild_auftrag *a, int *breite, int *hoehe, int *bytes_je_zeile);
/* 0 bei Erfolg, -1 bei defekten Daten, -2 ohne Speicher */
int  bild_umwandeln(const rohseite *r, const bild_auftrag *a, bild *ziel);

#endif
