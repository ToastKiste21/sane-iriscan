#!/bin/bash
# Ruft scanimage mit dem eigenen Backend gegen den simulierten Scanner auf.
# Umgebung: BAU (Bauordner, Standard ../build), SIM_* siehe simulator.c
b=$(realpath "${BAU:-$(dirname "$0")/../build}")
export LD_LIBRARY_PATH="$b/sim:$b/be" SANE_CONFIG_DIR="$b/etc"
[ -n "$VORLADEN" ] && export LD_PRELOAD="$VORLADEN"
exec "${PROG:-scanimage}" "$@"
