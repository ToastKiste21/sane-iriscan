/* iriscan-buttons: wartet auf Tastendruecke am Scanner und startet dafuer ein Programm.
 * Der Dienst belegt das Geraet je Abfrage nur kurz; Scanprogramme warten so lange (siehe WARTE_MS in sane.c).
 * Copyright (C) 2026 ToastKiste21
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include "../src/protokoll.h"

#include <errno.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;
static volatile sig_atomic_t ende;
static void auf_signal(int s) { (void)s; ende = 1; }
static void schlafe(int ms) { nanosleep(&(struct timespec){ ms / 1000, ms % 1000 * 1000000L }, NULL); }

enum { FENSTER_MS = 150, PAUSE_MS = 350, SUCHE_MS = 3000 };

static void starte(const char *programm, const ir_taste *t) {
    char taste[11], funktion[8], roh[24] = "";
    int n = 5, st;
    while (n > 1 && !t->taste[n - 1]) n--;           /* Nullen am Ende weglassen */
    for (int i = 0; i < n; i++) sprintf(taste + 2 * i, "%02x", t->taste[i]);
    for (int i = 0; i < 8; i++) sprintf(roh + 2 * i, "%02x", t->roh[i]);
    snprintf(funktion, sizeof funktion, "%u", t->funktion);
    fprintf(stderr, "button %s, function %s, state %u (raw %s)\n", taste, funktion, t->zustand, roh);
    if (!programm) return;
    char *arg[] = { (char *)programm, "--button", taste, "--function", funktion, NULL };
    pid_t pid;
    int r = posix_spawnp(&pid, programm, NULL, NULL, arg, environ);
    if (r) { fprintf(stderr, "%s: %s\n", programm, strerror(r)); return; }
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
        if (ende) kill(pid, SIGTERM);
    if (WIFEXITED(st) && WEXITSTATUS(st)) fprintf(stderr, "%s: exit status %d\n", programm, WEXITSTATUS(st));
}

static bool suchen(libusb_context *c, uint16_t vid, uint16_t pid, uint16_t kennung, ir_geraet *g, ir_faehigkeiten *f) {
    libusb_device **l;
    bool da = false;
    ssize_t n = libusb_get_device_list(c, &l);
    for (ssize_t i = 0; i < n && !da; i++) {
        struct libusb_device_descriptor d;
        if (libusb_get_device_descriptor(l[i], &d) || d.idVendor != vid || d.idProduct != pid) continue;
        ir_status s = ir_oeffnen(g, l[i], kennung, 0);
        if (s == IR_RECHTE) fprintf(stderr, "scanner found, but access denied (udev rule loaded?)\n");
        if (s) continue;
        s = ir_inquiry(g, f);
        if (s == IR_PROTOKOLL || s == IR_USB) {
            g->kennung = kennung == KENNUNG_IRIS ? KENNUNG_AVISION : KENNUNG_IRIS;
            s = ir_inquiry(g, f);
        }
        if (s) { ir_schliessen(g); continue; }
        ir_freigeben(g);
        da = true;
    }
    if (n >= 0) libusb_free_device_list(l, 1);
    return da;
}

int main(int argc, char **argv) {
    const char *programm = "iriscan-scan";
    unsigned vid = IRISCAN_VENDOR, pid = IRISCAN_PRO5, kennung = KENNUNG_IRIS;
    bool einmal = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--show")) programm = NULL;
        else if (!strcmp(argv[i], "--once")) einmal = true;
        else if (!strcmp(argv[i], "--command") && i + 1 < argc) programm = argv[++i];
        else if (!strcmp(argv[i], "--device") && i + 1 < argc && sscanf(argv[i + 1], "%x:%x:%x", &vid, &pid, &kennung) >= 2) i++;
        else {
            printf("Usage: iriscan-buttons [--show] [--once] [--command PROGRAM] [--device VID:PID[:CONTROL_ID]]\n"
                   "  --show    only print button codes, do not start anything\n"
                   "  --once    exit after the first button press\n");
            return strcmp(argv[i], "--help") ? 2 : 0;
        }
    }
    libusb_context *c;
    ir_debug_init();
    if (libusb_init(&c)) { fprintf(stderr, "cannot initialise libusb\n"); return 1; }
    struct sigaction a = { .sa_handler = auf_signal };
    sigaction(SIGINT, &a, NULL);
    sigaction(SIGTERM, &a, NULL);

    while (!ende) {
        ir_geraet g;
        ir_faehigkeiten f;
        if (!suchen(c, (uint16_t)vid, (uint16_t)pid, (uint16_t)kennung, &g, &f)) { schlafe(SUCHE_MS); continue; }
        fprintf(stderr, "scanner ready: %s %s (buttons via %s)\n", f.hersteller, f.modell, f.tasten_per_abfrage ? "polling" : "interrupt");
        ir_status s = IR_OK;
        bool gehalten = false;
        while (!ende) {
            ir_taste t = { 0 };
            s = ir_uebernehmen(&g, 0);
            if (s == IR_BELEGT) { schlafe(1000); continue; }      /* ein Scanprogramm arbeitet */
            if (s) break;
            s = ir_taste_lesen(&g, f.tasten_per_abfrage, &t, FENSTER_MS);
            ir_freigeben(&g);
            if (s) break;
            if (t.gedrueckt && t.zustand && !gehalten) {
                starte(programm, &t);
                if (einmal) ende = 1;
            } else if (t.gedrueckt && !t.zustand) {
                ir_debug(1, "report without pressed state: %02x %02x %02x", t.roh[0], t.roh[1], t.roh[6]);
            }
            gehalten = f.tasten_per_abfrage && t.zustand;         /* Abfrage meldet gehaltene Taste mehrfach */
            if (!ende) schlafe(PAUSE_MS);
        }
        if (s) fprintf(stderr, "connection to scanner lost: %s\n", ir_text(s));
        libusb_close(g.usb);
        if (!ende) schlafe(1000);
    }
    libusb_exit(c);
    return 0;
}
