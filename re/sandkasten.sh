#!/bin/bash
# Fuehrt einen Befehl mit Avisions Linux-Backend gegen den simulierten Scanner aus.
# Abgeschottet: kein Netz, keine USB-Geraete, kein Home; schreibbar ist nur das Arbeitsverzeichnis $AUS.
set -euo pipefail
hier=$(cd "$(dirname "$0")" && pwd)
root=$hier/original/avision/root
bau=$(realpath "${BAU:-$hier/../build}")
[ -e "$bau/sim/libusb-1.0.so.0" ] || { echo "Simulator fehlt in $bau; erst mit CMake bauen oder BAU=Bauordner setzen" >&2; exit 1; }
[ -d "$root/etc/sane.d" ] || { echo "Originaltreiber fehlt; erst re/originale-laden.sh ausfuehren" >&2; exit 1; }
AUS=${AUS:?Ausgabeordner in AUS angeben}
mkdir -p "$AUS"
mapfile -t simvars < <(env | grep '^SIM_' || true)
setz=(); for v in "${simvars[@]}"; do [[ $v ]] && setz+=(--setenv "${v%%=*}" "${v#*=}"); done
exec bwrap --unshare-all --die-with-parent --clearenv \
  --ro-bind /usr /usr --symlink usr/lib /lib --symlink usr/lib /lib64 --symlink usr/bin /bin \
  --proc /proc --dev /dev --tmpfs /tmp --tmpfs /etc --tmpfs /opt \
  --ro-bind /etc/ld.so.cache /etc/ld.so.cache --ro-bind /etc/passwd /etc/passwd \
  --bind "$AUS" /aus --dir /tmp/home \
  --ro-bind "$bau/sim/libusb-1.0.so.0" /sim/libusb-1.0.so.0 \
  --dir /etc/sane.d --ro-bind "$root/etc/sane.d" /vorlage-etc \
  --ro-bind "$root/opt/apps" /opt/apps \
  --setenv HOME /tmp/home --setenv PATH /usr/bin --setenv LD_LIBRARY_PATH /sim:/tmp/be --setenv LANG C.UTF-8 \
  --setenv SIM_ID 0638:2c5a --setenv SIM_KENNUNG eaa9 "${setz[@]}" --chdir /aus \
  /bin/bash -c 'cp -r /vorlage-etc/. /etc/sane.d/; echo avision_adv > /etc/sane.d/dll.conf; mkdir /tmp/be; [ -d /aus/DrvLog ] && ln -s /aus/DrvLog /tmp/DrvLog; ln -s /opt/apps/scanner-driver-avision/sane/libsane-avision_adv.so.1.0.22_1.0 /tmp/be/libsane-avision_adv.so.1; exec "$@"' _ "$@"
