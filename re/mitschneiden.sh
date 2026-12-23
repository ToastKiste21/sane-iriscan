#!/bin/bash
# Zeichnet Befehlsfolgen des Originaltreibers je Modus auf: mitschneiden.sh ZIEL
# Aufrufe laufen parallel, hoechstens 8 gleichzeitig.
set -u; cd "$(dirname "$0")" || exit; Z=$(realpath -m "${1:?Zielordner}")
eins(){ n=$1; quelle=$2; modus=$3; dpi=$4; shift 4
  d=$Z/$n; mkdir -p "$d/DrvLog"; echo 'DebugLevel 3' > "$d/DrvLog/Debug.conf"; : > "$d/usb.log"
  env "$@" AUS="$d" SIM_PROTOKOLL=/aus/usb.log timeout 15 ./sandkasten.sh scanimage --batch=/aus/%d.pnm --mode "$modus" --resolution "$dpi" --source "$quelle" > "$d/aus.txt" 2>&1
  echo "$n: $(grep -c ^CMD "$d/usb.log") Befehle, $(ls "$d" | grep -c pnm) Bilder, $(grep -vE 'rounded|Scanning' "$d/aus.txt" | tail -1)"; }
export -f eins; export Z
{ for d in 75 150 200 240 300 600; do for m in Color Gray Lineart; do
    echo "f-$m-$d|ADF Front|$m|$d|SIM_BLAETTER=1"; echo "d-$m-$d|ADF Duplex|$m|$d|SIM_BLAETTER=2"; done; done
  echo "r-Color-300|ADF Back|Color|300|SIM_BLAETTER=1"
  echo "leer|ADF Front|Color|300|SIM_BLAETTER=0"
  echo "kalib|ADF Duplex|Color|300|SIM_KALIB=1"
  echo "stau|ADF Duplex|Color|300|SIM_FEHLER=stau:1"
  echo "doppel|ADF Duplex|Color|300|SIM_FEHLER=doppel:1"
} | xargs -P 8 -d '\n' -I{} bash -c 'IFS="|" read -r a b c d e <<< "{}"; eins "$a" "$b" "$c" "$d" "$e"'
