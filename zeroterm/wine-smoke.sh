#!/bin/bash
# usage: wine-smoke.sh <shot.png>  (KEEP=1 leaves it running)
export WINEPREFIX=~/workspace/zeroterm-win81/wineprefix WINEDEBUG=${WDBG:--all} WINEARCH=win64 DISPLAY=:78
pgrep -f "Xvfb :78" >/dev/null || { Xvfb :78 -screen 0 1280x800x24 >/dev/null 2>&1 & sleep 2; }
[ -d "$WINEPREFIX" ] || { /usr/lib/wine/wine64 wineboot -i >/dev/null 2>&1; sleep 5; }
cd ~/workspace/zeroterm-win81/dist
ZERO_TERMINAL_WINPTY=${FORCE:-1} timeout ${WAIT:-300} /usr/lib/wine/wine64 ./zero-terminal.exe > /tmp/zt-wine.out 2>&1 &
sleep ${SHOTAT:-30}
import -window root "$1"
