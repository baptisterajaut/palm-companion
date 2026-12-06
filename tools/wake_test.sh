#!/bin/bash
# Treo wake experiment: one OBEX push to the Treo under a btmon capture, then a safe summary.
#
#   sudo tools/wake_test.sh A     Treo awake (screen on): normal push, records the Treo's OPP channel
#   sudo tools/wake_test.sh B     Treo awake: push straight to that channel (no SDP lookup)
#   sudo tools/wake_test.sh C     Treo untouched 30+ min: single push to that channel, with the PC's page
#                                 timeout raised from 5.12 s to 20.48 s for the attempt (the awake Treo
#                                 already takes ~4 s to answer a page). The adapter is power-cycled twice
#                                 to apply and restore it: other Bluetooth devices drop for a moment.
#
# One push per run, no retries: failed attempts have hard-locked the Treo. During C, nothing else may
# connect to the Treo (no desktop tray, no bluetoothctl). Runs btmon as root, the push and the summary
# as the calling user (obexd lives on the user's session bus). Files: /run/user/<uid>/palmcompanion-wake/
# The raw .btsnoop holds the Treo link key in clear: share only the summary, delete the raw file after.
set -u

TREO=${TREO:?usage: TREO=<treo-bdaddr> $0}
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
step="${1:-}"
case "$step" in A|B|C) ;; *) sed -n '2,13p' "$0"; exit 1 ;; esac
[ "$(id -u)" = 0 ] && [ -n "${SUDO_USER:-}" ] || { echo "run with sudo"; exit 1; }

uid="$SUDO_UID"
dir="/run/user/$uid/palmcompanion-wake"
as_user() { sudo -u "$SUDO_USER" env DBUS_SESSION_BUS_ADDRESS="unix:path=/run/user/$uid/bus" "$@"; }
as_user mkdir -p "$dir"

channel=""
if [ "$step" != A ]; then
	channel="$(cat "$dir/channel" 2>/dev/null)" || true
	[ -n "$channel" ] || { echo "no channel recorded: run step A first"; exit 1; }
fi

vcf="$dir/wake-$step.vcf"
printf 'BEGIN:VCARD\r\nVERSION:2.1\r\nN:%s;Reveil\r\nFN:Reveil %s\r\nEND:VCARD\r\n' "$step" "$step" | as_user tee "$vcf" >/dev/null

trace="$dir/trace-$step.btsnoop"
rm -f "$trace"
btmon -w "$trace" >/dev/null 2>&1 &
btmon_pid=$!
sleep 1

# Page timeout, in 0.625 ms slots, little-endian (mgmt Set Default System Configuration, type 0x0007).
# The kernel programs it when the adapter powers on, hence the power cycle.
page_timeout() {
	btmgmt set-sysconfig -v "0007:2:$1" && btmgmt power off && btmgmt power on && sleep 3
}
if [ "$step" = C ]; then
	echo "== page timeout -> 20.48 s"
	page_timeout 0080 || { echo "could not set the page timeout"; kill -INT "$btmon_pid"; exit 1; }
fi

echo "== step $step, $(date +%T), channel ${channel:-SDP lookup}"
as_user timeout 120 python3 -I "$ROOT/palm/tools/obex_push.py" "$TREO" "$vcf" $channel
echo "== push exit code $?"

sleep 3 # let the disconnect land in the trace
if [ "$step" = C ]; then
	echo "== page timeout -> back to 5.12 s"
	page_timeout 0020 || echo "!! restore failed: run  sudo btmgmt set-sysconfig -v 0007:2:0020  then power off/on"
fi
kill -INT "$btmon_pid"
wait "$btmon_pid" 2>/dev/null
chown "$SUDO_USER" "$trace"
chmod 600 "$trace"

summary="$dir/summary-$step.txt"
as_user python3 -I "$ROOT/tools/bt_trace.py" "$trace" | as_user tee "$summary"

if [ "$step" = A ]; then
	ch="$(grep -oE 'RFCOMM channel [0-9]+' "$summary" | head -1 | grep -oE '[0-9]+')"
	if [ -n "$ch" ]; then
		echo "$ch" | as_user tee "$dir/channel" >/dev/null
		echo "== Treo OPP channel: $ch (saved for B and C)"
	else
		echo "== no RFCOMM channel in the trace: did the push reach the Treo?"
	fi
fi
echo "== summary saved: $summary"
