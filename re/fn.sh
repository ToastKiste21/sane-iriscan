#!/bin/bash
# Zeigt dekompilierte Funktionen: fn.sh iris|ad215 Muster...
cd "$(dirname "$(readlink -f "$0")")/arbeit" || exit; d=$1; shift
for m in "$@"; do awk -v m="$m" '/^\/\/==== /{p=($0 ~ m)} p' "$d.c"; done
