#!/bin/bash
# vf4-nx: a short run in Eden. Copies the .nro and build/data to Eden's SD
# (sdmc/switch/vf4-nx/), runs it N seconds (60 by default), closes it and
# shows the end of the game's log (vf4-nx.log) and Eden's errors.
#   tools/run_eden.sh [seconds]
# For runs to compare: CLEAN=1 starts with no backup, SETTINGS="hash=1"
# writes user/settings.txt (otherwise it is removed), LOG_OUT=file keeps the
# whole log, NRO=file runs another .nro (vf4-nx-debug.nro).
# If an Eden is already running (another port's session) it does nothing.
# Eden's folder: EDEN=... in the environment or in tools/local.sh (not in git);
# its data: %APPDATA%\eden (EDEN_DATA to change it).
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
SECS=${1:-60}
[ -f "$ROOT/tools/local.sh" ] && . "$ROOT/tools/local.sh"
if [ -z "$EDEN" ] || [ ! -x "$EDEN/eden.exe" ]; then
    echo "set EDEN to Eden's folder (the one with eden.exe), here or in tools/local.sh"
    exit 1
fi
if [ -z "$EDEN_DATA" ]; then
    APPDATA_WIN=$(cmd.exe /c 'echo %APPDATA%' 2>/dev/null | tr -d '\r')
    EDEN_DATA="$(wslpath "$APPDATA_WIN")/eden"
fi
SD="$EDEN_DATA/sdmc/switch/vf4-nx"
if tasklist.exe 2>/dev/null | grep -qi '^eden'; then
    echo "Eden is already running (another session?): try later"
    exit 1
fi
mkdir -p "$SD/data" "$SD/user"
cp "${NRO:-$ROOT/vf4-nx.nro}" "$SD/vf4-nx.nro"
for f in VF41_S.BIN dimm.key; do
    cmp -s "$ROOT/build/data/$f" "$SD/data/$f" || cp "$ROOT/build/data/$f" "$SD/data/"
done
rm -f "$SD/vf4-nx.log"
[ -n "$CLEAN" ] && rm -f "$SD/user/backup.bin"
if [ -n "$SETTINGS" ]; then printf '%s\n' $SETTINGS > "$SD/user/settings.txt"; else rm -f "$SD/user/settings.txt"; fi
NRO_WIN=$(wslpath -w "$SD/vf4-nx.nro")
(cd "$EDEN" && ./eden.exe -g "$NRO_WIN" >/dev/null 2>&1 &)
sleep "$SECS"
taskkill.exe /IM eden.exe /F >/dev/null 2>&1 || true
sleep 2
[ -n "$LOG_OUT" ] && cp "$SD/vf4-nx.log" "$LOG_OUT" 2>/dev/null || true
echo "=== vf4-nx.log"
tail -n 40 "$SD/vf4-nx.log" 2>/dev/null || echo "(no log)"
echo "=== Eden (errors)"
grep -E '<Error>|<Critical>' "$EDEN_DATA/log/eden_log.txt" 2>/dev/null | grep -v Stubbed | head -15 | cut -c1-200
