"""Summarises a btmon capture of a push to the Treo: only what tells who dropped the link and why.

The raw btsnoop file holds the Treo's link key in clear: this prints a whitelist of fields only
(never key or PIN bytes), so the summary is safe to paste. Delete the raw file after use.

Wake experiment (one push per capture, no retries, never while the tray or bluetoothctl connects):
  1. sudo btmon -w /run/user/$UID/treo.btsnoop          (your terminal; Ctrl-C after the push)
  2. python3 -I palm/tools/obex_push.py <treo-bdaddr> <file.vcf> [channel]
  3. sudo chown $USER /run/user/$UID/treo.btsnoop
     python3 -I tools/bt_trace.py /run/user/$UID/treo.btsnoop
  Step A, Treo awake (screen on): baseline; read the OPP RFCOMM channel from the SDP lines.
  Step B, Treo awake, push with that channel: checks the SDP-free path.
  Step C, Treo untouched 30+ min, single push with the channel. What decides it:
    Connect Complete status   0x04 Page Timeout: radio not listening | 0x10 Accept Timeout: host too slow
                              0x00 Success: link came up, look at the disconnect reason
    Disconnect Complete reason 0x08 Connection Timeout: Treo went silent mid-link (crashed)
                              0x13 Remote User Terminated: Treo closed it | 0x16 Local Host: PC gave up
    Unexpected Role Change, Mode Change (sniff), authentication, L2CAP PSMs other than 1 (SDP) and
    3 (RFCOMM): BlueZ doing more than the push.

Usage: python3 -I tools/bt_trace.py <file.btsnoop>
"""
import re
import subprocess
import sys

# Frame headers kept; everything else (packet counts, local controller chatter) is dropped.
KEEP_HEADER = re.compile(
    r"Create Connec|Connect Complete|Connect Request|Disconnect|Role Change|Mode Change|Authentication|"
    r"Link Key Requ|Link Key Notif|PIN Code|IO Capability|Simple Pairing|Encryption Change|"
    r"Remote Name|Remote Supported Features|Remote Version|Page Timeout|Write Page T|Command Status|BR-ACL"
)
# Fields kept under a kept header. Key, PIN and raw data lines never match.
KEEP_FIELD = re.compile(r"^\s*(Status|Reason|Role|Mode|Interval|Timeout|PSM|Result|Channel|Error|Address|"
                        r"L2CAP: |RFCOMM: |SDP: |Opcode)")


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    out = subprocess.run(["btmon", "-P", "-t", "-r", sys.argv[1]], capture_output=True, text=True, check=True).stdout
    block = []
    for line in out.splitlines() + ["<end>"]:
        if line and not line[0].isspace():
            emit(block)
            block = [line]
        elif block:
            block.append(line)


def rfcomm_channels(block):
    """RFCOMM channel numbers: offered in an SDP record, or opened by a SABM frame (channel = dlci / 2)."""
    found = []
    lines = [l.strip() for l in block]
    if any("(UIH)" in l for l in lines):
        return found  # payload frame: the channel is already known from its SABM
    for i, l in enumerate(lines):
        if l == "RFCOMM (0x0003)":
            for nxt in lines[i + 1:i + 4]:
                if re.fullmatch(r"0x[0-9a-f]{2}", nxt):
                    found.append("SDP offers RFCOMM channel %d" % int(nxt, 16))
                    break
        m = re.search(r"dlci 0x([0-9a-f]+)", l)
        if m and int(m.group(1), 16):  # dlci 0 is the multiplexer control channel
            found.append("RFCOMM channel %d" % (int(m.group(1), 16) >> 1))
    return found


def emit(block):
    if not block or not KEEP_HEADER.search(block[0]):
        return
    head = block[0]
    when = head.rsplit(" ", 1)[-1]
    title = re.sub(r"\s+#\d+.*$", "", head).strip()
    fields = [f.strip() for f in block[1:] if KEEP_FIELD.match(f)]
    if "Command Status" in head and "Status: Success (0x00)" in fields:
        return  # only failed commands are interesting
    if "BR-ACL" in head:  # data frames: signalling only, no RFCOMM payload (UIH) frames
        fields = [f for f in fields if f.startswith(("L2CAP:", "RFCOMM:", "SDP:", "PSM", "Result"))
                  and "(UIH)" not in f] + rfcomm_channels(block)
        if not fields:
            return
        title = "ACL " + ("rx" if head.startswith(">") else "tx")
    text = when + "  " + title + ("  | " + " | ".join(fields) if fields else "")
    print(text)


if __name__ == "__main__":
    main()
