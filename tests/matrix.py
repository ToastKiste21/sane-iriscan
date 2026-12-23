#!/usr/bin/env python3
"""Scannt alle Modi gegen den Simulator, prueft die Bilder und vergleicht die Befehlsfolge
mit der des Originaltreibers (re/mitschneiden.sh), falls deren Mitschnitte vorliegen.
Aufruf: matrix.py BAUORDNER ARBEITSORDNER [REFERENZORDNER]"""
import os, subprocess, sys, itertools
from concurrent.futures import ThreadPoolExecutor
from PIL import Image

hier = os.path.dirname(os.path.abspath(__file__))
bau, arbeit = map(os.path.abspath, sys.argv[1:3])
ref = os.path.abspath(sys.argv[3]) if len(sys.argv) > 3 else None
QUELLE = {"f": "ADF Front", "d": "ADF Duplex", "r": "ADF Back"}
# Befehle, die Avisions Linux-Programm zusaetzlich zum eigentlichen Treiber absetzt oder die nur Zustand abfragen
def befehle(datei):
    folge, zeilen = [], open(datei).read().split("\n")
    for i, z in enumerate(zeilen):
        if not z.startswith("CMD"):
            assert not any(w in z for w in ("PHASENFEHLER", "UNGUELTIG")), (datei, z)
            continue
        c = z.split("] ")[1].split()
        art = c[0] + ("/" + c[3] + c[4] if c[0] in ("a8", "aa") else "")
        if art in ("e2", "e8", "a8/0069"): continue
        c[1] = c[2] = "KK"
        daten = ""
        if i + 1 < len(zeilen) and zeilen[i + 1].startswith(" OUT") :
            daten = zeilen[i + 1].split("] ")[1].split()
            if art == "e4":
                daten[0] = daten[1] = "KK"
                # Rundungsfehler im Original: bei 240 dpi 2591 statt 2592 Einheiten Breite, Pixelzahl gleich
                if daten[15:19] == ["00", "00", "0a", "1f"]: daten[18] = "20"
            if art == "aa/0081": daten[:2] = ["--", "--"]  # im Original uninitialisierter Speicher
            if art == "aa/008b": daten = daten[:4]      # eigene Quantisierungstabellen
        folge.append((" ".join(c), " ".join(daten)))
    return folge

def eins(t):
    seite, modus, dpi = t
    n = f"{seite}-{modus}-{dpi}"; d = f"{arbeit}/{n}"
    os.makedirs(d, exist_ok=True)
    log = f"{d}/usb.log"
    open(log, "w").close()
    blaetter = 2 if seite == "d" else 1
    e = dict(os.environ, BAU=bau, SIM_PROTOKOLL=log, SIM_BLAETTER=str(blaetter), SANE_DEBUG_IRISCAN="2")
    r = subprocess.run([f"{hier}/lauf.sh", "-d", "iriscan:libusb:001:006", f"--batch={d}/%d.pnm", "--mode", modus, "--resolution", str(dpi),
                        "--source", QUELLE[seite]], env=e, capture_output=True, text=True, timeout=55)
    open(f"{d}/aus.txt", "w").write(r.stderr)
    fehler = []
    if r.returncode not in (0, 7): fehler.append(f"Rueckgabe {r.returncode}: {r.stderr[-300:]}")
    soll = 2 * blaetter if seite == "d" else 1
    dateien = sorted(f for f in os.listdir(d) if f.endswith(".pnm"))
    if len(dateien) != soll: fehler.append(f"{len(dateien)} statt {soll} Bilder")
    for f in dateien:
        i = Image.open(f"{d}/{f}"); hinten = seite == "r" or (seite == "d" and int(f[:-4]) % 2 == 0)
        b, h = round(210 / 25.4 * dpi), round(297 / 25.4 * dpi)
        if abs(i.width - b) > 1 or abs(i.height - h) > 3: fehler.append(f"{f}: {i.size} statt {(b, h)}")
        art = {"Color": "RGB", "Gray": "L", "Lineart": "1"}[modus]
        if i.mode != art: fehler.append(f"{f}: Modus {i.mode}")
        # Sollwerte wie pixel() im Simulator; Ausschnitt mittig im 219,456 mm breiten Papierweg
        for x, y in ((.05, .05), (.5, .5), (.9, .1), (.1, .8), (.95, .95)):
            gx = ((219.456 - 210) / 2 + x * 210) / 219.456; gy = y * 297 / 297.0
            c = [gx * 255, gy * 255, 220 if hinten else 40]
            if gx < 1/8 and gy < 1/8: c = [0, 255, 0] if hinten else [255, 0, 0]
            ist = i.getpixel((int(x * (i.width - 1)), int(y * (i.height - 1))))
            if art == "RGB": ok = all(abs(a - s) < 14 for a, s in zip(ist, c))
            else:
                g = sum(c) / 3
                ok = abs(ist - g) < 12 if art == "L" else abs(g - 128) < 15 or (ist > 0) == (g >= 128)
                c = g
            if not ok: fehler.append(f"{f} bei {x},{y}: {ist} statt {c}")
    if ref and os.path.exists(f"{ref}/{n}/usb.log"):
        a, b = befehle(f"{ref}/{n}/usb.log"), befehle(log)
        # Bildbloecke: Anzahl haengt von der Kompression ab, also zusammenfassen
        def kurz(f):
            f = [x for x in f if not x[0].startswith("e3")]
            return [k for k, _ in itertools.groupby(f)]
        a, b = kurz(a), kurz(b)
        if a != b:
            for x, y in itertools.zip_longest(a, b):
                if x != y: fehler.append(f"Folge weicht ab:\n     Original {x}\n     eigen    {y}"); break
    return n, fehler

faelle = [(s, m, d) for d in (75, 150, 200, 240, 300, 600) for m in ("Color", "Gray", "Lineart") for s in "fd"] + [("r", "Color", 300)]
with ThreadPoolExecutor(8) as p: erg = list(p.map(eins, faelle))
for n, f in erg:
    if f: print("FEHLER", n, "\n   " + "\n   ".join(x[:600] for x in f))
print(f"{sum(not f for _, f in erg)} von {len(erg)} in Ordnung" + (", Befehlsfolge mit Original verglichen" if ref else ""))
sys.exit(any(f for _, f in erg))
