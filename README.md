# sane-iriscan

Inoffizieller Linux-Treiber (SANE-Backend) für den **IRIScan Pro 5**, USB `0a38:0163`, mit Dienst für die Gerätetasten.

> **Ungetestet an Hardware.** Das Protokoll stammt aus dem Reverse Engineering der Originaltreiber. Geprüft ist es nur gegen
> einen simulierten Scanner: Dort sendet das Backend dieselben Befehle wie der Originaltreiber. Was am Gerät noch offen ist,
> steht [unten](#erster-test-am-gerät).

**Kann:** Farbe, Grau, S/W; 75–600 dpi; Vorder-, Rückseite, Duplex; Stapel; Scanbereich; lange Seiten; Doppeleinzug-Erkennung,
falls das Gerät sie meldet. **Kann nicht:** Firmware-Updates, Tastenanzeige ändern, OCR.

## Installieren
Pakete baut `paket/bauen.sh debian|ubuntu|fedora|opensuse|arch` im Container nach `ausgabe/<Distribution>/<Zeit>/`. Danach zum Beispiel (`ZEIT` = neuester Ordner):
```sh
sudo apt install ./ausgabe/debian/ZEIT/sane-iriscan_*.deb
sudo dnf install --nogpgcheck ./ausgabe/fedora/ZEIT/sane-iriscan-*.rpm
sudo zypper install --allow-unsigned-rpm ./ausgabe/opensuse/ZEIT/sane-iriscan-*.rpm
sudo pacman -U ausgabe/arch/ZEIT/sane-iriscan-*.pkg.tar.zst
```
Andere Distributionen (nötig: CMake, C-Compiler, pkg-config und die Entwicklerpakete zu SANE, libusb-1.0, libjpeg):
```sh
cmake -B build && cmake --build build && sudo cmake --install build
```
Den Ordner der SANE-Backends findet CMake selbst; sonst `-DSANE_BACKEND_DIR=…`. Das Paket `sane` der Distribution bleibt unverändert.

## Benutzen
Scanner neu anstecken, dann `scanimage -L` oder ein SANE-Programm wie Simple Scan oder Skanpage.
```sh
scanimage --source "ADF Duplex" --mode Color --resolution 300 --format=png --batch=seite%03d.png
```
| Option | Bedeutung |
|---|---|
| `--source` | `ADF Front`, `ADF Back`, `ADF Duplex` |
| `--center-alignment` | Bereich mittig zum Einzug legen (Standard; gilt, solange der linke Rand 0 ist) |
| `--long-paper` | Bereiche bis 3 m, höchstens 300 dpi; am Gerät ungeprüft |
| `--double-feed-detection` | bei zwei Blättern auf einmal anhalten |

Fehlersuche: `SANE_DEBUG_IRISCAN=3 scanimage -L` (4 zeigt jeden Befehl). Weitere USB-IDs und Kennungen: `/etc/sane.d/iriscan.conf`.

## Gerätetasten
```sh
iriscan-tasten --anzeigen                       # Codes der Tasten anzeigen
mkdir -p ~/.config/iriscan                      # Vorlage: tasten.conf im Doku-Ordner des Pakets
systemctl --user enable --now iriscan-tasten    # Dienst einschalten
```
Ein Tastendruck startet `iriscan-scan`. Es scannt mit dem passenden Profil aus `~/.config/iriscan/tasten.conf` und legt ein PDF ab,
ohne `img2pdf` Einzelbilder. Ohne Konfiguration: Duplex, Farbe, 300 dpi, Ordner `Scans` unter Dokumente.

## Erster Test am Gerät
1. `SANE_DEBUG_IRISCAN=3 scanimage -L`, dann eine Seite mit 300 dpi. Zeigt Kennung und Inquiry-Daten.
2. Duplex: Stimmen Reihenfolge und Zuordnung der Seiten? Danach Stapel, 200 und 600 dpi.
3. Streifen im Bild oder die Meldung „verlangt eine Kalibrierung“? Der Weißabgleich ist nicht umgesetzt.
4. `iriscan-tasten --anzeigen` und alle Tasten drücken.

Offen sind außerdem lange Seiten und die USB-ID der Variante „Pro 5 File“. Hat sie eine andere ID, gehört diese in `iriscan.conf`
**und** in die udev-Regel.

## Entwickeln
`ctest --test-dir build` testet gegen `tests/simulator.c` (nötig: `scanimage`, Python mit Pillow); `-DSANITIZE=ON` baut mit ASan/UBSan.
Für den Vergleich mit dem Originaltreiber (nötig: `bwrap`, `7z`, `bsdtar`), nach dem Bauen in `build`: `re/originale-laden.sh`,
`re/mitschneiden.sh ORDNER`, dann CMake mit `-DREFERENZ=ORDNER` (vollständiger Pfad) neu aufrufen.
Protokoll: [doku/protokoll.md](doku/protokoll.md). Originaldateien und Dekompilate gehören nicht ins Repo.

Lizenz: GPL-2.0-or-later. Kein Produkt von IRIS oder Avision.
