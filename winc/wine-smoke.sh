#!/bin/bash
# usage: wine-smoke.sh <dir-with-winc.exe> <shot.png> [args...]
DIR=$1; SHOT=$2; shift 2
export WINEPREFIX=~/workspace/winc-win81/wineprefix WINEDEBUG=${WDBG:--all} WINEARCH=win64
export DISPLAY=:77
pkill -f "Xvfb :77" 2>/dev/null
Xvfb :77 -screen 0 1280x800x24 >/dev/null 2>&1 &
XV=$!
sleep 2
[ -d "$WINEPREFIX" ] || { /usr/lib/wine/wine64 wineboot -i >/dev/null 2>&1; sleep 5; }
cd "$DIR"
timeout ${WAIT:-60} /usr/lib/wine/wine64 ./winc.exe "$@" > /tmp/winc-wine.out 2>&1 &
W=$!
sleep ${SHOTAT:-35}
xdotool search --name "" getwindowname %@ 2>/dev/null | sort -u | head -10
import -window root "$SHOT" 2>/dev/null
[ -n "$KEEP" ] && exit 0
kill $W 2>/dev/null; /usr/lib/wine/wineserver -k 2>/dev/null; kill $XV 2>/dev/null
echo "--- wine output:"; head -30 /tmp/winc-wine.out
