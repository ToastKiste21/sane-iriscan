# sane-iriscan

[English](README.md) | **Deutsch**

Inoffizieller Linux-Treiber (SANE-Backend) für den Dokumentenscanner **IRIScan Pro 5**, USB-ID `0a38:0163`, mit einem kleinen Dienst
für die Gerätetasten. IRIS selbst liefert nur Treiber für Windows und macOS.

> [!WARNING]
> **Noch nicht an echter Hardware getestet.** Das Protokoll stammt aus dem Reverse Engineering der Herstellertreiber. Bisher lief das Backend nur
> gegen einen simulierten Scanner; dort sendet es dieselben Befehle wie Avisions Linux-Treiber für diese Scannerfamilie. Wer das Gerät hat:
> [Testergebnisse](#gesucht-erster-test-an-echter-hardware) sind sehr willkommen.

## Funktionen
- Farbe, Grau und Schwarzweiß, 75–600 dpi
- Vorderseite, Rückseite und Duplex, automatischer Einzug, Scanbereich
- Lange Seiten und Doppeleinzug-Erkennung, falls der Scanner sie meldet
- Tastendienst: Taste drücken, PDF erhalten
- Normale SANE-Schnittstelle, daher sollten Programme wie Simple Scan oder Skanpage funktionieren (getestet nur mit `scanimage`)

Bewusst nicht enthalten: Firmware-Updates, Schreiben in den Gerätespeicher, Ändern der Tastenanzeige. Texterkennung übernehmen andere Programme.

## Installieren
Beta-Pakete für x86_64 liegen auf der [Release-Seite](https://github.com/ToastKiste21/sane-iriscan/releases). Sie sind nicht signiert; Prüfsummen stehen in `SHA256SUMS`.
```sh
sudo apt install ./sane-iriscan_0.2.0_debian_amd64.deb                                   # Debian stable
sudo apt install ./sane-iriscan_0.2.0_ubuntu24.04_amd64.deb                              # Ubuntu 24.04
sudo dnf install --nogpgcheck ./sane-iriscan-0.2.0-1.fedora.x86_64.rpm                   # Fedora
sudo zypper install --allow-unsigned-rpm ./sane-iriscan-0.2.0-1.opensuse.x86_64.rpm      # openSUSE Tumbleweed
sudo pacman -U ./sane-iriscan-0.2.0-1-x86_64.pkg.tar.zst                                 # Arch
```

### Selbst bauen
Nötig sind CMake, ein C-Compiler, pkg-config und die Entwicklerpakete zu SANE, libusb-1.0 und libjpeg.
```sh
# Debian/Ubuntu:  sudo apt install build-essential cmake pkg-config libsane-dev libusb-1.0-0-dev libjpeg-dev sane-utils
# Fedora:         sudo dnf install gcc cmake sane-backends-devel sane-backends libusb1-devel libjpeg-turbo-devel
# openSUSE:       sudo zypper install gcc cmake pkgconf sane-backends-devel sane-backends libusb-1_0-devel libjpeg8-devel
# Arch:           sudo pacman -S --needed base-devel cmake sane libusb libjpeg-turbo
git clone https://github.com/ToastKiste21/sane-iriscan && cd sane-iriscan
cmake -B build && cmake --build build && sudo cmake --install build
```
Ein richtiges Paket, das sich über die Paketverwaltung wieder entfernen lässt, baut und prüft Docker:
```sh
packaging/build.sh debian      # oder ubuntu, fedora, opensuse, arch; Ergebnis in dist/
```
Die Pakete sind nicht signiert: `dnf install --nogpgcheck` bzw. `zypper install --allow-unsigned-rpm` verwenden. Bauen, Installieren, Laden und
Entfernen sind in Containern von Debian stable, Ubuntu 24.04, Fedora, openSUSE Tumbleweed und Arch geprüft (nur x86_64).

Das Paket `sane` der Distribution bleibt unverändert. Den Ordner der Backends findet CMake selbst, sonst hilft `-DSANE_BACKEND_DIR=…`.

## Benutzen
Scanner neu anstecken, dann:
```sh
scanimage -L
scanimage --source "ADF Duplex" --mode Color --resolution 300 --format=png --batch=seite%03d.png
```
| Option | Bedeutung |
|---|---|
| `--source` | `ADF Front`, `ADF Back` oder `ADF Duplex` |
| `--center-alignment` | Bereich mittig zum Einzug legen (Standard; gilt, solange der linke Rand 0 ist) |
| `--long-paper` | Bereiche bis 3 m, höchstens 300 dpi |
| `--double-feed-detection` | anhalten, wenn zwei Blätter auf einmal kommen |

### Tasten
```sh
iriscan-buttons --show                          # Code jeder gedrückten Taste anzeigen
systemctl --user enable --now iriscan-buttons   # Dienst einschalten
```
Ein Tastendruck startet `iriscan-scan`. Es legt ein PDF ab, ohne `img2pdf` Einzelbilder. Standard: Duplex, Farbe, 300 dpi, Ordner `Scans` unter
Dokumente. Für eigene Einstellungen je Taste [`buttons/buttons.conf`](buttons/buttons.conf) nach `~/.config/iriscan/buttons.conf` kopieren.

## Gesucht: erster Test an echter Hardware
Bitte ein Issue mit dieser Ausgabe öffnen:
```sh
SANE_DEBUG_IRISCAN=3 scanimage -L
```
Vorher bitte durchsehen, sie kann Gerätedaten enthalten. Diese Punkte lassen sich nur mit einem Scanner klären:
1. Hört er auf die Kennung `2200` von IRIS? Sonst versucht das Backend `eaa9`.
2. Kommen Duplexseiten in der richtigen Reihenfolge?
3. Gibt es Streifen oder die Meldung „scanner requests a calibration“? Der Weißabgleich ist nicht umgesetzt.
4. Welche Codes senden die Tasten (`iriscan-buttons --show`)?
5. Klappen lange Seiten sowie 200 und 600 dpi?
6. Welche USB-ID hat die Variante „Pro 5 File“ (`lsusb`)? Eine neue ID gehört in `/etc/sane.d/iriscan.conf` und in die udev-Regel.

## Entwickeln
```sh
ctest --test-dir build -j2      # nötig: scanimage und Python mit Pillow
cmake -B build-asan -DSANITIZE=ON
```
Die Tests lassen das Backend gegen `tests/simulator.c` laufen, einen Ersatz für libusb mit simuliertem Scanner. Das Protokoll steht in
[docs/protocol.de.md](docs/protocol.de.md); Belegtes und Vermutetes sind dort getrennt. Kommentare und Bezeichner im Code sind deutsch. Issues und
Pull Requests sind auf Deutsch und Englisch willkommen.

Vergleich mit dem Herstellertreiber wiederholen (nötig: `bwrap`, `7z`, `bsdtar`): in `build` bauen, mit `re/originale-laden.sh` die Treiber laden, mit
`re/mitschneiden.sh /voller/pfad/ref` aufzeichnen, dann CMake mit `-DREFERENZ=/voller/pfad/ref` neu aufrufen.

## Herkunft und Lizenz
Das Protokoll wurde durch Analyse und Dekompilieren der öffentlich erhältlichen Treiber von IRIS und Avision ermittelt, um den Scanner unter Linux nutzbar zu machen. Das
war kein Clean-Room-Verfahren, der Code ist aber neu geschrieben: Das Repository enthält weder Herstellercode noch Binärdateien oder Dekompilate.
Bitte auch keine beisteuern.

Das Projekt entstand mit Hilfe eines KI-Assistenten (Claude).

[GPL-2.0-or-later](LICENSE), ohne jede Gewährleistung. Die Programme nutzen libjpeg; diese Software beruht teilweise auf der Arbeit der Independent JPEG
Group. IRIScan ist eine Marke ihres Inhabers. Das Projekt steht in keiner Verbindung zu IRIS, Canon oder Avision.
