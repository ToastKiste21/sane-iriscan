/* Scanauftrag: Blaetter einziehen und Seiten als Rohdaten liefern.
 * Copyright (C) 2026 ToastKiste21
 * SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef IRISCAN_SCANNER_H
#define IRISCAN_SCANNER_H

#include "bild.h"
#include "protokoll.h"
#include <stdatomic.h>

typedef enum { SEITE_VORN = 1, SEITE_DUPLEX = 4, SEITE_HINTEN = 5 } seitenwahl;   /* Werte des Geraets */

typedef struct {
    bool       farbe;
    seitenwahl seiten;
    unsigned   dpi;             /* gewuenscht; das Geraet arbeitet mit geraet_x/geraet_y */
    uint32_t   laenge;          /* Fenster, 1/300 Zoll */
    bool       doppeleinzug;    /* Ultraschall einschalten */
} auftrag;

typedef struct {
    ir_geraet g;
    ir_faehigkeiten f;
    bool offen, im_auftrag, blatt_laeuft;
    bool papier_bekannt, papier;
    uint8_t duplex_art;
    uint8_t quant[128];
    auftrag a;                  /* laufender Auftrag */
    atomic_bool abbruch;        /* setzt sane_cancel, loescht das Aufraeumen danach */
    rohseite seite[2];          /* 0 = vorn (oder einzige Seite), 1 = hinten */
} scanner;

void geraete_aufloesung(unsigned dpi, unsigned *x, unsigned *y);
ir_status scanner_oeffnen(scanner *s, libusb_device *dev, uint16_t kennung, int warte_ms);
void      scanner_schliessen(scanner *s);
/* Zieht ein Blatt ein; danach liegen eine bzw. zwei Seiten in s->seite */
ir_status scanner_blatt(scanner *s, const auftrag *a);
void      scanner_auftrag_ende(scanner *s);
void      rohseite_leeren(rohseite *r);

#endif
