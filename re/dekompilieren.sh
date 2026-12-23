#!/bin/bash
# Dekompiliert IRIS-Original (x86_64-Teil) und Avision-Modul nach re/arbeit/ (nicht in Git).
set -euo pipefail
cd "$(dirname "$(readlink -f "$0")")"; mkdir -p arbeit/ghidra
G=${GHIDRA:-/opt/ghidra}/support/analyzeHeadless
R="original/mac/ica/IRIS Scanner.app/Contents/Resources"
llvm-lipo "$R/IRIScanPro5.dylib" -thin x86_64 -output arbeit/iris.dylib
cp original/avision/root/opt/apps/scanner-driver-avision/sane/avision_adv/AD215_x64.so.1.0 arbeit/ad215.so
for f in iris.dylib ad215.so; do
  "$G" "$PWD/arbeit/ghidra" "p_${f%%.*}" -import "$PWD/arbeit/$f" -overwrite -scriptPath "$PWD" \
     -postScript DekompiliereAlles.java "$PWD/arbeit/${f%%.*}.c" >"arbeit/${f%%.*}.log" 2>&1 &
done
wait; wc -l arbeit/*.c
