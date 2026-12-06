#!/bin/bash
# Headless CloudpilotEmu (cp-uarm, Tungsten E2) driver: runs in a private Xvfb so no window
# pops up on the desktop, and exposes screenshot/tap/CLI commands for scripted checks.
#
#   tools/emu.sh start [session]   start Xvfb + cp-uarm (default session: roms/e2-session.bin)
#   tools/emu.sh cmd <cli command>  send a cp-uarm CLI command (install, launch "Name", db-list...)
#   tools/emu.sh shot [file.png]    screenshot the emulator (default: $STATE/shot.png)
#   tools/emu.sh tap <x> <y>        click at window coordinates
#   tools/emu.sh log                last CLI output lines
#   tools/emu.sh stop
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CPUARM="${CPUARM:-$HOME/.local/bin/cp-uarm}"
STATE="${EMU_STATE:-${XDG_RUNTIME_DIR:-/tmp}/palmcompanion-emu}"
XDISP="${EMU_DISPLAY:-:99}"
mkdir -p "$STATE"

case "${1:-}" in
start)
	session="${2:-$ROOT/roms/e2-session.bin}"
	pgrep -f "Xvfb $XDISP" >/dev/null || { Xvfb "$XDISP" -screen 0 800x1000x24 >"$STATE/xvfb.log" 2>&1 & sleep 1; }
	rm -f "$STATE/in"; mkfifo "$STATE/in"
	# Keep a writer open so cp-uarm's CLI never sees EOF on stdin.
	nohup sleep infinity >"$STATE/in" 2>/dev/null &
	echo $! >"$STATE/holder.pid"
	DISPLAY="$XDISP" SDL_VIDEODRIVER=x11 WAYLAND_DISPLAY= nohup "$CPUARM" --no-sound --display 320x320 \
		"$session" <"$STATE/in" >"$STATE/emu.log" 2>&1 &
	echo $! >"$STATE/emu.pid"
	echo "started cp-uarm pid $(cat "$STATE/emu.pid") on $XDISP"
	;;
cmd)
	shift; echo "$*" >"$STATE/in"
	;;
shot)
	out="${2:-$STATE/shot.png}"
	wid="$(DISPLAY="$XDISP" xdotool search --onlyvisible --class cp-uarm 2>/dev/null | head -1 || true)"
	if [ -n "$wid" ]; then import -display "$XDISP" -window "$wid" "$out"; else import -display "$XDISP" -window root "$out"; fi
	echo "$out"
	;;
tap)
	wid="$(DISPLAY="$XDISP" xdotool search --onlyvisible --class cp-uarm | head -1)"
	DISPLAY="$XDISP" xdotool mousemove --window "$wid" "$2" "$3" click 1
	;;
log)
	grep -vE '^ MEM:|framebuffer not in RAM' "$STATE/emu.log" | tail -"${2:-15}"
	;;
stop)
	for f in emu holder; do [ -f "$STATE/$f.pid" ] && kill "$(cat "$STATE/$f.pid")" 2>/dev/null || true; rm -f "$STATE/$f.pid"; done
	pkill -f "Xvfb $XDISP" || true
	;;
*)
	sed -n '2,12p' "$0"; exit 1
	;;
esac
