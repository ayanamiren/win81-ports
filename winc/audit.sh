#!/bin/bash
# usage: audit.sh file.exe  -> prints imports and the ones not declared for Win8.1 (0x0603) but declared for Win10
EXE=$1
x86_64-w64-mingw32-objdump -p "$EXE" | awk '/DLL Name:/{dll=$3; next} dll && /^\t[0-9a-f]+\t +[0-9]+ +[A-Za-z_]/{print tolower(dll)" "$3} /^$/{ }' | sort -u > "$EXE.imports"
T=~/workspace/codex-win81/tmp
echo "imports: $(wc -l < "$EXE.imports")"
awk '{print $2}' "$EXE.imports" | sort -u > /tmp/imp_names
echo "--- Win10-only (in 0A00 headers, not in 0603):"
comm -12 /tmp/imp_names <(comm -13 <(sort -u $T/ids0603.txt) <(sort -u $T/ids0A00.txt))
echo "--- not in any header (check manually):"
comm -23 /tmp/imp_names <(sort -u $T/ids0A00.txt) | tr '\n' ' '; echo
