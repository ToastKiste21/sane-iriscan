# sane-iriscan

**English** | [Deutsch](README.de.md)

Unofficial Linux driver (SANE backend) for the **IRIScan Pro 5** document scanner, USB ID `0a38:0163`, with a small daemon for
the scanner's buttons. IRIS only ships drivers for Windows and macOS.

> [!WARNING]
> **Not yet tested on real hardware.** The protocol was reverse engineered from the vendor drivers. So far the backend has only
> run against a simulated scanner, where it sends the same commands as Avision's Linux driver for this scanner family. If you own the
> scanner, [your test results](#help-wanted-first-test-on-real-hardware) are very welcome.

## Features
- Colour, gray and black/white, 75–600 dpi
- Front, back and duplex, automatic document feeder, scan area
- Long pages, and double feed detection if the scanner reports support for it
- Button daemon: press a button, get a PDF
- Standard SANE interface, so programs such as Simple Scan or Skanpage should work (tested with `scanimage` only)

Deliberately left out: firmware updates, writing to the scanner's memory, changing the button display. OCR is a job for other tools.

## Install
Beta packages for x86_64 are on the [releases page](https://github.com/ToastKiste21/sane-iriscan/releases). They are unsigned; compare the checksums in `SHA256SUMS`.
```sh
sudo apt install ./sane-iriscan_0.2.0_debian_amd64.deb                                   # Debian stable
sudo apt install ./sane-iriscan_0.2.0_ubuntu24.04_amd64.deb                              # Ubuntu 24.04
sudo dnf install --nogpgcheck ./sane-iriscan-0.2.0-1.fedora.x86_64.rpm                   # Fedora
sudo zypper install --allow-unsigned-rpm ./sane-iriscan-0.2.0-1.opensuse.x86_64.rpm      # openSUSE Tumbleweed
sudo pacman -U ./sane-iriscan-0.2.0-1-x86_64.pkg.tar.zst                                 # Arch
```

### Build it yourself
You need CMake, a C compiler, pkg-config and the development files of SANE, libusb-1.0 and libjpeg.
```sh
# Debian/Ubuntu:  sudo apt install build-essential cmake pkg-config libsane-dev libusb-1.0-0-dev libjpeg-dev sane-utils
# Fedora:         sudo dnf install gcc cmake sane-backends-devel sane-backends libusb1-devel libjpeg-turbo-devel
# openSUSE:       sudo zypper install gcc cmake pkgconf sane-backends-devel sane-backends libusb-1_0-devel libjpeg8-devel
# Arch:           sudo pacman -S --needed base-devel cmake sane libusb libjpeg-turbo
git clone https://github.com/ToastKiste21/sane-iriscan && cd sane-iriscan
cmake -B build && cmake --build build && sudo cmake --install build
```
To get a real package that your package manager can remove again, let Docker build and check it:
```sh
packaging/build.sh debian      # or ubuntu, fedora, opensuse, arch; result in dist/
```
The packages are unsigned: use `dnf install --nogpgcheck` or `zypper install --allow-unsigned-rpm`. They have been built,
installed, loaded and removed in containers of Debian stable, Ubuntu 24.04, Fedora, openSUSE Tumbleweed and Arch (x86_64 only).

Your distribution's `sane` package stays untouched. CMake finds the backend folder itself; override it with `-DSANE_BACKEND_DIR=…`.

## Use
Reconnect the scanner, then:
```sh
scanimage -L
scanimage --source "ADF Duplex" --mode Color --resolution 300 --format=png --batch=page%03d.png
```
| Option | Meaning |
|---|---|
| `--source` | `ADF Front`, `ADF Back` or `ADF Duplex` |
| `--center-alignment` | centre the scan area on the feeder (default; applies while the left edge is 0) |
| `--long-paper` | areas up to 3 m, at most 300 dpi |
| `--double-feed-detection` | stop when two sheets are fed at once |

### Buttons
```sh
iriscan-buttons --show                          # print the code of each button you press
systemctl --user enable --now iriscan-buttons   # start the daemon
```
A button press runs `iriscan-scan`, which saves a PDF, or single images if `img2pdf` is missing. Defaults: duplex, colour, 300 dpi, folder
`Scans` in your documents. To change this per button, copy [`buttons/buttons.conf`](buttons/buttons.conf) to `~/.config/iriscan/buttons.conf`.

## Help wanted: first test on real hardware
Please open an issue with the output of
```sh
SANE_DEBUG_IRISCAN=3 scanimage -L
```
Please check it first: it can contain device details. These points can only be settled with a scanner:
1. Does it answer to the control ID `2200` used by IRIS? The backend falls back to `eaa9`.
2. Do duplex pages arrive in the right order?
3. Are there streaks, or the message "scanner requests a calibration"? Calibration is not implemented.
4. Which codes do the buttons send (`iriscan-buttons --show`)?
5. Do long pages and 200/600 dpi work?
6. Which USB ID does the "Pro 5 File" variant have (`lsusb`)? A new ID must be added to `/etc/sane.d/iriscan.conf` and to the udev rule.

## Development
```sh
ctest --test-dir build -j2      # needs scanimage and Python with Pillow
cmake -B build-asan -DSANITIZE=ON
```
The tests run the backend against `tests/simulator.c`, a stand-in for libusb with a simulated scanner. The protocol is described in
[docs/protocol.md](docs/protocol.md), which separates confirmed from assumed facts. Code comments and identifiers are in German; issues
and pull requests are welcome in English or German.

To repeat the comparison with the vendor driver (needs `bwrap`, `7z`, `bsdtar`): build in `build`, run `re/originale-laden.sh` to download the
drivers and `re/mitschneiden.sh /full/path/ref` to record them, then run CMake again with `-DREFERENZ=/full/path/ref`.

## Origin and licence
The protocol was worked out by analysing and decompiling the publicly available IRIS and Avision drivers, for interoperability with Linux. This was not a
clean-room process, but the code was written from scratch: the repository contains no vendor code, binaries or decompiled output. Please do
not add any.

The project was developed with the help of an AI assistant (Claude).

[GPL-2.0-or-later](LICENSE), without any warranty. Binaries link to libjpeg; this software is based in part on the work of the Independent JPEG Group.
IRIScan is a trademark of its owner. This project is not affiliated with or endorsed by IRIS, Canon or Avision.
