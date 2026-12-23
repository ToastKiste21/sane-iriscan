#!/bin/bash
# Laeuft im Container: bauen, testen, Paket installieren, laden, deinstallieren. Ergebnis nach /ausgabe
set -eo pipefail
sorte=$1; version=$2; PS4='+ '
export DEBIAN_FRONTEND=noninteractive LANG=C.UTF-8
case $sorte in
  debian|ubuntu) apt-get update -qq; apt-get install -y -qq --no-install-recommends build-essential cmake pkg-config file \
      libsane-dev libusb-1.0-0-dev libjpeg-dev sane-utils python3-pil img2pdf >/dev/null; art=DEB ;;
  fedora) dnf -y -q install gcc cmake rpm-build pkgconf sane-backends-devel sane-backends libusb1-devel libjpeg-turbo-devel python3-pillow \
      python3 img2pdf >/dev/null 2>&1 || dnf -y -q install gcc cmake rpm-build pkgconf sane-backends-devel sane-backends libusb1-devel \
      libjpeg-turbo-devel python3-pillow >/dev/null 2>&1; art=RPM ;;
  opensuse) zypper -q -n install gcc cmake rpm-build pkgconf sane-backends-devel sane-backends libusb-1_0-devel libjpeg8-devel \
      python3-Pillow tar gzip >/dev/null; art=RPM ;;
  arch) pacman -Syu --noconfirm --needed base-devel cmake sane libusb libjpeg-turbo python-pillow img2pdf >/dev/null; art=ARCH ;;
esac
mkdir -p /bau && cd /bau && tar xf /quelle.tar.gz && cd "sane-iriscan-$version"
cmake -B build -DCMAKE_INSTALL_PREFIX=/usr | grep SANE-Backends
cmake --build build > /tmp/bau.log 2>&1 || { tail -40 /tmp/bau.log; exit 1; }
grep -iE 'warning|error' /tmp/bau.log || true
ctest --test-dir build -j2 --output-on-failure | tail -60
if [ "$art" = ARCH ]; then
  useradd -m bauer; mkdir /pk; cp paket/PKGBUILD /pk; cp /quelle.tar.gz "/pk/sane-iriscan-$version.tar.gz"; chown -R bauer /pk
  (cd /pk && runuser -u bauer -- makepkg -f > /tmp/makepkg.log 2>&1 || { tail -40 /tmp/makepkg.log; exit 1; })
  rm -f /pk/*-debug-*; cp /pk/*.pkg.tar.zst /ausgabe/
  pacman -U --noconfirm /ausgabe/*.pkg.tar.zst >/dev/null; liste="pacman -Qlq sane-iriscan"; weg="pacman -R --noconfirm sane-iriscan"
else
  (cd build && cpack -G "$art" >/dev/null && cpack -G TGZ >/dev/null && cp ./*."${art,,}" ./*.tar.gz /ausgabe/)
  if [ "$art" = DEB ]; then apt-get install -y -qq /ausgabe/*.deb >/dev/null; liste="dpkg -L sane-iriscan"; weg="apt-get purge -y -qq sane-iriscan"
  else
    # wie im README; die Pakete sind nicht signiert
    if [ "$sorte" = fedora ]; then dnf -y -q install --nogpgcheck /ausgabe/*.rpm >/dev/null 2>&1; else zypper -q -n install --allow-unsigned-rpm /ausgabe/*.rpm >/dev/null; fi
    liste="rpm -ql sane-iriscan"; weg="rpm -e sane-iriscan"; rpm -qp --requires /ausgabe/*.rpm | grep -v rpmlib | sed 's/^/  braucht /'; fi
fi
$liste | grep -vE '/$' | while read -r p; do [ -d "$p" ] || echo "  $p"; done
echo "--- Laden ueber die Systemkonfiguration, simuliertes Geraet"
mkdir /sim; cp build/sim/libusb-1.0.so.0 /sim/
LD_LIBRARY_PATH=/sim scanimage -L
(cd /tmp && LD_LIBRARY_PATH=/sim SIM_BLAETTER=2 scanimage -d iriscan:libusb:001:006 --source "ADF Duplex" --format=png --batch=p%d.png 2>&1 | tail -1)
[ "$(ls /tmp/p*.png | wc -l)" = 4 ]
iriscan-tasten --help >/dev/null; iriscan-scan --help
$weg >/dev/null 2>&1
reste=$(find / -xdev \( -path /bau -o -path /pk -o -path /ausgabe -o -path /proc \) -prune -o -name '*iriscan*' -print 2>/dev/null | grep -vE '/var/(log|lib|cache)/' || true)
[ -z "$reste" ] || { echo "Reste nach dem Deinstallieren:"; echo "$reste"; exit 1; }
scanimage -L >/dev/null; chown -R "$BESITZER" /ausgabe
echo "ERGEBNIS $sorte: in Ordnung"
