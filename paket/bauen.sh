#!/bin/bash
# Baut und prueft das Paket im Container der jeweiligen Distribution. Ergebnis: ausgabe/<sorte>/
# Aufruf: paket/bauen.sh debian|ubuntu|fedora|opensuse|arch
set -e
cd "$(dirname "$0")/.."
sorte=${1:?Aufruf: bauen.sh debian|ubuntu|fedora|opensuse|arch}
case $sorte in
  debian) bild=debian:stable ;; ubuntu) bild=ubuntu:24.04 ;; fedora) bild=fedora:latest ;;
  opensuse) bild=opensuse/tumbleweed ;; arch) bild=archlinux:latest ;; *) echo "unbekannt: $sorte"; exit 2 ;;
esac
version=$(sed -n 's/^project(.* VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)
ziel=$PWD/ausgabe/$sorte/$(date +%Y%m%d-%H%M%S)
mkdir -p "$ziel"; quelle=$ziel/sane-iriscan-$version-quelle.tar.gz
git archive --format=tar.gz --prefix="sane-iriscan-$version/" -o "$quelle" HEAD
docker run --rm --cpus 6 -e BESITZER="$(id -u):$(id -g)" -v "$quelle:/quelle.tar.gz:ro" -v "$ziel:/ausgabe" \
  -v "$PWD/paket/im-container.sh:/lauf.sh:ro" "$bild" bash /lauf.sh "$sorte" "$version"
echo "Pakete: $ziel"
