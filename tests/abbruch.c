/* Ruft sane_cancel aus einem Signal zu zufaelligen Zeitpunkten waehrend sane_start und sane_read auf.
 * Danach muss die Seite mit SANE_STATUS_CANCELLED enden. Aufruf (ueber lauf.sh): abbruch SAAT SEKUNDEN
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include <dlfcn.h>
#include <sane/sane.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

static SANE_Handle h;
static void (*p_cancel)(SANE_Handle);
static volatile sig_atomic_t im_aufruf, getroffen;
static void alarm_kam(int s) { (void)s; if (im_aufruf) getroffen = 1; p_cancel(h); }
static void stelle(long us) { setitimer(ITIMER_REAL, &(struct itimerval){ .it_value = { us / 1000000, us % 1000000 } }, NULL); }
static double jetzt(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }

int main(int c, char **v) {
    if (c < 3) return 2;
    void *b = dlopen("libsane-iriscan.so.1", RTLD_NOW);
    if (!b) { fprintf(stderr, "%s\n", dlerror()); return 2; }
    SANE_Status (*p_init)(SANE_Int *, SANE_Auth_Callback) = dlsym(b, "sane_iriscan_init");
    SANE_Status (*p_open)(SANE_String_Const, SANE_Handle *) = dlsym(b, "sane_iriscan_open");
    SANE_Status (*p_opt)(SANE_Handle, SANE_Int, SANE_Action, void *, SANE_Int *) = dlsym(b, "sane_iriscan_control_option");
    SANE_Status (*p_start)(SANE_Handle) = dlsym(b, "sane_iriscan_start");
    SANE_Status (*p_read)(SANE_Handle, SANE_Byte *, SANE_Int, SANE_Int *) = dlsym(b, "sane_iriscan_read");
    void (*p_close)(SANE_Handle) = dlsym(b, "sane_iriscan_close");
    void (*p_exit)(void) = dlsym(b, "sane_iriscan_exit");
    p_cancel = (void (*)(SANE_Handle))dlsym(b, "sane_iriscan_cancel");
    static SANE_Byte puffer[32768];
    char quelle[32] = "ADF Duplex";
    SANE_Word dpi = 150;
    SANE_Int n;
    if (p_init(&n, NULL) || p_open("", &h) || p_opt(h, 4, SANE_ACTION_SET_VALUE, quelle, &n) || p_opt(h, 3, SANE_ACTION_SET_VALUE, &dpi, &n)) return 2;
    sigaction(SIGALRM, &(struct sigaction){ .sa_handler = alarm_kam }, NULL);
    srand((unsigned)atoi(v[1]));
    double ab = jetzt(), start = ab;
    SANE_Status r;
    for (int i = 0; i < 2; i++) { if (p_start(h)) return 2; while (!(r = p_read(h, puffer, sizeof puffer, &n))) { } }
    long blatt = (long)((jetzt() - start) * 1e6);        /* Dauer fuer Vorder- und Rueckseite */
    int laeufe = 0, treffer = 0, verpasst = 0;
    while (jetzt() - ab < atof(v[2])) {
        getroffen = 0;
        stelle(1 + (long)((double)rand() / RAND_MAX * blatt * 1.1));
        for (int seite = 0; seite < 2; seite++) {
            im_aufruf = 1; r = p_start(h); im_aufruf = 0;
            while (!r) { im_aufruf = 1; r = p_read(h, puffer, sizeof puffer, &n); im_aufruf = 0; }
            if (getroffen || r != SANE_STATUS_EOF) break;
        }
        stelle(0);
        laeufe++;
        if (getroffen) { treffer++; if (r != SANE_STATUS_CANCELLED) verpasst++; }
        else if (r != SANE_STATUS_EOF && r != SANE_STATUS_CANCELLED) { fprintf(stderr, "Status %d\n", r); return 1; }
        p_cancel(h);
    }
    p_close(h);
    p_exit();
    printf("%d Laeufe, %d Abbrueche im Aufruf, %d ohne Wirkung\n", laeufe, treffer, verpasst);
    /* Wenige Mikrosekunden vor und nach dem Aufruf zaehlen als "im Aufruf"; darum eine kleine Toleranz */
    return treffer < 5 || verpasst > 1 + treffer / 50;
}
