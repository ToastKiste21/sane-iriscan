#!/usr/bin/env python3
"""Fehler- und Sonderfaelle gegen den simulierten Scanner. Aufruf: faelle.py BAUORDNER"""
import glob, os, re, shutil, signal, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor
hier = os.path.dirname(os.path.abspath(__file__)); wurzel = os.path.dirname(hier); bau = os.path.abspath(sys.argv[1])
asan = b"__asan_init" in open(f"{bau}/be/libsane-iriscan.so.1", "rb").read()
VOR = " ".join(subprocess.run(["gcc", f"-print-file-name={l}"], capture_output=True, text=True).stdout.strip() for l in ("libasan.so", "libubsan.so")) if asan else ""
D = ["-d", "iriscan:libusb:001:006", "--mode", "Color", "--resolution", "150"]

def umgebung(d, sim):
    return dict(os.environ, BAU=bau, VORLADEN=VOR, SIM_PROTOKOLL=f"{d}/usb.log", SANE_DEBUG_IRISCAN="2",
                ASAN_OPTIONS="detect_leaks=1:abort_on_error=0:exitcode=99",
                UBSAN_OPTIONS="print_stacktrace=1", **sim)
def ende(log):   # Blatt- und Auftragsende muessen immer gesendet sein
    b = re.findall(r"CMD\[?[^]]*\] (e[67]) .. .. .* (0[02])$", log, re.M)
    auf = b.count(("e6", "02")); zu = b.count(("e7", "02")); start = b.count(("e6", "00")); stop = b.count(("e7", "00"))
    return auf == zu and start == stop

def scan(name, sim, arg, rc, bilder, text="", sauber=True, pruef=None):
    d = tempfile.mkdtemp(prefix="iriscan-"); open(f"{d}/usb.log", "w").close()
    try:
        a = D + arg + [f"--batch={d}/%d.pnm"]
        r = subprocess.run([f"{hier}/lauf.sh", *a], env=umgebung(d, sim), capture_output=True, text=True, timeout=50)
        log = open(f"{d}/usb.log").read(); n = len(glob.glob(f"{d}/*.pnm")); f = []
        if r.returncode != rc: f.append(f"Rueckgabe {r.returncode} statt {rc}")
        if n != bilder: f.append(f"{n} statt {bilder} Bilder")
        if text and text.lower() not in r.stderr.lower(): f.append(f"Meldung '{text}' fehlt")
        if re.search("Sanitizer|runtime error", r.stderr): f.append("Sanitizer meldet einen Fehler")
        if "PHASENFEHLER" in log or ("UNGUELTIG" in log and "SIM_KENNUNG" not in sim): f.append("Protokollfehler")
        if sauber and not ende(log): f.append("Blatt/Auftrag nicht beendet")
        if pruef and (e := pruef(d, log)): f.append(e)
        return name, f, r.stderr[-2500:]
    finally: shutil.rmtree(d)

def groesse(b, h):
    def p(d, log):
        k = open(f"{d}/1.pnm", "rb").read(60).split(b"\n"); k = [z for z in k if not z.startswith(b"#")]
        g = tuple(map(int, k[1].split())); return None if abs(g[0] - b) < 2 and abs(g[1] - h) < 3 else f"Groesse {g} statt {(b, h)}"
    return p
def flag(d, log): return None if re.search(r"OUT\[96\](?: ..){62} 10 ", log) else "Schalter fuer Doppeleinzug nicht gesetzt"
def auftrag_zu(d, log): return None if re.search(r"CMD.* e7 .* 02$", log, re.M) else "Auftrag nicht beendet"
def keine_nvram(d, log): return "NVRAM angefasst" if re.search(r"CMD.* a[8a] .. .. 00 69", log) else None

def abbruch(name, sig, n_signale):
    """Strg-C waehrend eines langen Stapels: scanimage ruft sane_cancel auf."""
    d = tempfile.mkdtemp(prefix="iriscan-"); open(f"{d}/usb.log", "w").close()
    try:
        p = subprocess.Popen([f"{hier}/lauf.sh", *D, "--resolution", "300", "--source", "ADF Duplex", f"--batch={d}/%d.pnm"],
                             env=umgebung(d, {"SIM_BLAETTER": "500"}), stderr=subprocess.PIPE, text=True)
        ab = time.time()
        while time.time() - ab < 15 and not os.path.exists(f"{d}/2.pnm"): time.sleep(.02)
        for _ in range(n_signale): p.send_signal(sig)
        _, err = p.communicate(timeout=20); f = []
        if not ende(open(f"{d}/usb.log").read()): f.append("Blatt/Auftrag nicht beendet")
        if re.search("Sanitizer|runtime error", err): f.append("Sanitizer meldet einen Fehler")
        return name, f, err[-2500:]
    finally: p.kill(); shutil.rmtree(d)

def tasten(name, sim, soll):
    d = tempfile.mkdtemp(prefix="iriscan-"); open(f"{d}/usb.log", "w").close()
    try:
        os.makedirs(f"{d}/iriscan"); os.makedirs(f"{d}/bin")
        open(f"{d}/iriscan/tasten.conf", "w").write(
            f"[standard]\nordner = {d}/aus\nbefehl = echo $IRISCAN_DATEI > {d}/fertig\ndpi = 100\n[taste 05 funktion 3]\nquelle = ADF Front\nmodus = Gray\n")
        with open(f"{d}/bin/scanimage", "w") as s: s.write(f'#!/bin/sh\nunset LD_PRELOAD\nexec "{hier}/lauf.sh" "$@"\n')
        os.chmod(f"{d}/bin/scanimage", 0o755)
        # Der Dienst darf den Scanbefehl nicht mit seiner eigenen Belegung blockieren
        e = umgebung(d, sim) | {"XDG_CONFIG_HOME": d, "PATH": f"{d}/bin:{os.environ['PATH']}", "PROG": f"{bau}/iriscan-tasten", "DBUS_SESSION_BUS_ADDRESS": "unix:path=/nichts"}
        # lauf.sh im Unterprozess soll scanimage starten, nicht wieder den Dienst
        open(f"{d}/bin/scanimage", "w").write(f'#!/bin/sh\nunset LD_PRELOAD\nPROG=/usr/bin/scanimage exec "{hier}/lauf.sh" "$@"\n')
        # Ohne vorgeladenes ASan, sonst werden Lecks in Python (img2pdf) gemeldet
        open(f"{d}/bin/scan", "w").write(f'#!/bin/sh\nunset LD_PRELOAD\nexec "{wurzel}/tasten/iriscan-scan" "$@"\n'); os.chmod(f"{d}/bin/scan", 0o755)
        r = subprocess.run([f"{hier}/lauf.sh", "--einmal", "--programm", f"{d}/bin/scan"], env=e, capture_output=True, text=True, timeout=50)
        f = []
        if soll not in r.stderr: f.append(f"'{soll}' fehlt")
        ziel = open(f"{d}/fertig").read().strip() if os.path.exists(f"{d}/fertig") else ""
        if not ziel or not os.path.exists(ziel): f.append("kein Ergebnis")
        elif shutil.which("img2pdf") and not (ziel.endswith(".pdf") and open(ziel, "rb").read(5) == b"%PDF-"): f.append("kein PDF")
        if "1 Seite(n)" not in r.stderr: f.append("Profil der Taste nicht angewendet")
        if glob.glob(f"{d}/aus/.iriscan-*"): f.append("Zwischendateien uebrig")
        if re.search("Sanitizer|runtime error", r.stderr): f.append("Sanitizer meldet einen Fehler")
        return name, f, (r.stdout + r.stderr)[-2500:]
    finally: shutil.rmtree(d)

DX = ["--source", "ADF Duplex"]
F = [
 (scan, "leer", {"SIM_BLAETTER": "0"}, [], 7, 0, "out of documents"),
 (scan, "Stapel", {"SIM_BLAETTER": "5"}, [], 0, 5, "", True, keine_nvram),
 (scan, "Stau im 2. Blatt", {"SIM_BLAETTER": "3", "SIM_FEHLER": "stau:2"}, ["--resolution", "600"], 6, 1, "jammed"),
 (scan, "Stau Duplex", {"SIM_BLAETTER": "3", "SIM_FEHLER": "stau:2"}, DX, 6, 2, "jammed"),
 (scan, "Klappe offen", {"SIM_FEHLER": "klappe:1"}, [], 8, 0, "cover", False, auftrag_zu),
 (scan, "Abbruch am Geraet", {"SIM_BLAETTER": "3", "SIM_FEHLER": "abbruch:2"}, ["--resolution", "600"], 2, 1),
 (scan, "abgezogen", {"SIM_BLAETTER": "3", "SIM_FEHLER": "abziehen:2"}, DX, 9, 2, "I/O", False),
 (scan, "Doppeleinzug an", {"SIM_BLAETTER": "3", "SIM_INQUIRY": "59=11,4d=01", "SIM_FEHLER": "doppel:2"}, ["--double-feed-detection=yes", "--resolution", "600"], 6, 1, "jammed", True, flag),
 (scan, "Kennung Avision", {"SIM_KENNUNG": "eaa9"}, [], 0, 1, "versuche eaa9", False),
 (scan, "kurz belegt (Tastendienst)", {"SIM_BELEGT": "5"}, [], 0, 1),
 (scan, "dauerhaft belegt", {"SIM_BELEGT": "1000"}, [], 1, 0, "busy", False),
 (scan, "Duplex Art 0", {"SIM_DUPLEX": "0", "SIM_BLAETTER": "2"}, DX, 0, 4),
 (scan, "Duplex Art 6", {"SIM_DUPLEX": "6", "SIM_BLAETTER": "2"}, DX, 0, 4),
 (scan, "Duplex Art 2", {"SIM_DUPLEX": "2"}, DX, 9, 0, "nicht umgesetzt"),
 (scan, "DRI 0", {"SIM_DRI": "0"}, [], 0, 1),
 (scan, "DRI klein", {"SIM_DRI": "7"}, [], 0, 1),
 (scan, "ohne JPEG", {"SIM_KEIN_JPEG": "1"}, [], 0, 1),
 (scan, "ohne JPEG, Duplex", {"SIM_KEIN_JPEG": "1"}, DX, 0, 2),
 (scan, "Kalibrierung verlangt", {"SIM_KALIB": "1"}, [], 0, 1, "nicht umgesetzt"),
 (scan, "kurzes Blatt", {"SIM_LAENGE": "1500"}, [], 0, 1, "", True, groesse(1240, 750)),
 (scan, "Ausschnitt", {}, ["-l", "20", "-t", "30", "-x", "50.8", "-y", "25.4"], 0, 1, "", True, groesse(300, 150)),
 (scan, "lange Seite", {"SIM_LAENGE": "9000"}, ["--long-paper=yes", "-y", "700"], 0, 1, "", True, groesse(1240, 4134)),
 (abbruch, "Strg-C", signal.SIGINT, 1),
 (tasten, "Taste per Interrupt", {"SIM_TASTE": "01 05 00 00 00 00 03"}, "Taste 05, Funktion 3"),
 (tasten, "Taste per Abfrage", {"SIM_TASTE": "01 05 00 00 00 00 03", "SIM_INQUIRY": "7d=20"}, "Taste 05, Funktion 3"),
]
with ThreadPoolExecutor(8) as p: erg = list(p.map(lambda f: f[0](*f[1:]), F))
for n, f, aus in erg:
    print("FEHLER" if f else "ok    ", n, *(f"\n      {x}" for x in f), *( ["\n" + aus] if f else []))
print(f"{sum(not f for _, f, _ in erg)} von {len(erg)} in Ordnung" + (" (mit ASan/UBSan)" if asan else ""))
sys.exit(any(f for _, f, _ in erg))
