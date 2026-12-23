#!/bin/bash
# Laedt die Originaltreiber fuer die Protokollanalyse und entpackt sie nur.
# Es wird nichts installiert oder ausgefuehrt. Ergebnis: re/original/ (nicht in Git).
set -euo pipefail
cd "$(dirname "$(readlink -f "$0")")"
Z=original; mkdir -p "$Z"
hole() { # datei sha256 url
  if ! echo "$2  $Z/$1" | sha256sum -c --status 2>/dev/null; then
    curl -fL --retry 3 -o "$Z/$1.teil" "$3"
    echo "$2  $Z/$1.teil" | sha256sum -c --status || { echo "Pruefsumme falsch: $1" >&2; exit 1; }
    mv "$Z/$1.teil" "$Z/$1"
  fi
}
B=https://download.irislink.com/Exe/Products/Sheetfed_scanner/IRIScan_Pro5
hole iris-mac.pkg 53781e7bc42d96e7333a6b9352de49060769af7c1870aa90a14e1f66c7c78b75 "$B/IRIS-Scanner-Pro5_cd22n21.pkg" &
hole iris-win.zip 28020e919b854db5e7ebb56533bf4b8dd5ee9e41113b5fbe4523dd1ae85a9945 "$B/IRIScanPro5_driver_6.20.19289.zip" &
hole avision-linux.tar.gz 26a8271f1b96f0d7f79d90408f485fbd2f80de01751b0255cc24e700bc265677 "https://www.dropbox.com/scl/fi/7veh5qvegiqji0eerrobn/scanner-driver-avision_deb64_0.1.0.26090_20260331.tar.gz?rlkey=0s4w2zb7senh7307qyi13e5q8&dl=1" &
for j in $(jobs -p); do wait "$j"; done
rm -rf "$Z"/{mac,win,avision}; mkdir -p "$Z"/{mac/pkg,mac/ica,win,avision/roh,avision/root}
7z x -y -o"$Z/mac/pkg" "$Z/iris-mac.pkg" >/dev/null
bsdtar --no-same-owner -xf "$Z/mac/pkg/ica.pkg/Payload" -C "$Z/mac/ica"
7z x -y -o"$Z/win" "$Z/iris-win.zip" >/dev/null
bsdtar -xf "$Z/avision-linux.tar.gz" -C "$Z/avision/roh"
deb=$(find "$Z/avision/roh" -name '*.deb' -print -quit)
bsdtar -xOf "$deb" 'data.tar*' | bsdtar --no-same-owner -xf - -C "$Z/avision/root"
echo "fertig: $PWD/$Z"
