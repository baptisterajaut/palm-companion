"""Fake Treo: plays the Palm side of the protocol from the PC, to test the Android app without the Palm app.

Connects to the phone's SPP service through BlueZ (ProfileManager1 client profile + Device1.ConnectProfile),
sends HELLO, prints every line the phone sends, and reads commands on stdin:
  r <id> <text>     quick reply to notification <id>
  d <id>            dismiss notification <id>
  c <action>        call action (answer, reject, hangup)
  q                 quit
Unacked actions are resent after a reconnection, as the Palm will. seq starts at the PC's Unix time,
close to the phone's TIME that a Palm without a stored counter starts from (PROTOCOL.md).

Usage: python3 -I fake_treo.py <phone-bdaddr>    (phone paired with this PC, app link started)
"""
import os
import sys
import time

import dbus
import dbus.mainloop.glib
import dbus.service
from gi.repository import GLib

SPP_UUID = "00001101-0000-1000-8000-00805f9b34fb"
PROFILE_PATH = "/palmcompanion/faketreo"
ESC = {b"\\": b"\\\\", b"\t": b"\\t", b"\n": b"\\n", b"\r": b"\\r"}


def escape(field: bytes) -> bytes:
    return b"".join(ESC.get(bytes([c]), bytes([c])) for c in field)


def unescape(field: bytes) -> bytes:
    rev = {v[1:2]: k for k, v in ESC.items()}
    out, i = b"", 0
    while i < len(field):
        if field[i:i + 1] == b"\\":
            out += rev.get(field[i + 1:i + 2], b"?")
            i += 2
        else:
            out += field[i:i + 1]
            i += 1
    return out


def show(line: bytes):
    fields = [unescape(f).decode("cp1252", "replace") for f in line.split(b"\t")]
    if fields[0] == "NOTIF" and len(fields) == 8:
        _, nid, app, conv, sender, posted, flags, body = fields
        when = time.strftime("%H:%M", time.localtime(int(posted)))
        print("NOTIF #%s [%s] %s%s %s%s: %s" % (nid, app, conv + " / " if conv else "", sender, when,
                                               " (r)" if "r" in flags else "", body), flush=True)
    else:
        print("<< " + " | ".join(fields), flush=True)


class FakeTreo(dbus.service.Object):
    def __init__(self, bus):
        super().__init__(bus, PROFILE_PATH)
        self.fd = None
        self.buf = b""
        self.seq = int(time.time())
        self.pending = {}  # seq -> line, until ACK

    @dbus.service.method("org.bluez.Profile1", in_signature="", out_signature="")
    def Release(self):
        pass

    @dbus.service.method("org.bluez.Profile1", in_signature="oha{sv}", out_signature="")
    def NewConnection(self, device, fd, props):
        self.fd = fd.take()
        print("connected:", device, flush=True)
        GLib.io_add_watch(self.fd, GLib.IO_IN | GLib.IO_HUP | GLib.IO_ERR, self.on_data)
        self.write([b"HELLO", b"1", b"Fake Treo", b"0"])

    @dbus.service.method("org.bluez.Profile1", in_signature="o", out_signature="")
    def RequestDisconnection(self, device):
        print("disconnect requested", flush=True)

    def write(self, fields):
        line = b"\t".join(escape(f) for f in fields) + b"\n"
        if self.fd is None:
            print("(not connected, kept for later)", flush=True)
            return
        os.write(self.fd, line)
        print(">> " + line.decode("cp1252").rstrip("\n").replace("\t", " | "), flush=True)

    def action(self, fields):
        self.seq += 1
        line = [fields[0], str(self.seq).encode()] + fields[1:]
        self.pending[self.seq] = line
        self.write(line)

    def on_data(self, fd, cond):
        data = os.read(fd, 4096) if cond & GLib.IO_IN else b""
        if not data:
            print("disconnected", flush=True)
            os.close(fd)
            self.fd = None
            loop.quit()
            return False
        self.buf += data
        while b"\n" in self.buf:
            line, self.buf = self.buf.split(b"\n", 1)
            if not line:
                continue
            show(line)
            fields = line.split(b"\t")
            if fields[0] == b"ACK":
                self.pending.pop(int(fields[1]), None)
            elif fields[0] == b"STATE_END":
                for s in sorted(self.pending):
                    self.write(self.pending[s])
        return True


def on_stdin(treo, src, cond):
    cmd = sys.stdin.readline()
    if not cmd or cmd.strip() == "q":
        loop.quit()
        return False
    parts = cmd.rstrip("\n").split(" ", 2)
    enc = lambda s: s.encode("cp1252", "replace")  # noqa: E731
    if parts[0] == "r" and len(parts) == 3:
        treo.action([b"REPLY", enc(parts[1]), enc(parts[2])])
    elif parts[0] == "d" and len(parts) == 2:
        treo.action([b"DISMISS", enc(parts[1])])
    elif parts[0] == "c" and len(parts) == 2:
        treo.action([b"CALL_ACT", enc(parts[1])])
    else:
        print("commands: r <id> <text> | d <id> | c <action> | q", flush=True)
    return True


def main():
    global loop
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
    bus = dbus.SystemBus()
    treo = FakeTreo(bus)
    mgr = dbus.Interface(bus.get_object("org.bluez", "/org/bluez"), "org.bluez.ProfileManager1")
    mgr.RegisterProfile(PROFILE_PATH, SPP_UUID, {"Role": "client", "Name": "Fake Treo"})
    dev_path = "/org/bluez/hci0/dev_" + sys.argv[1].upper().replace(":", "_")
    dev = dbus.Interface(bus.get_object("org.bluez", dev_path), "org.bluez.Device1")
    loop = GLib.MainLoop()
    GLib.io_add_watch(sys.stdin, GLib.IO_IN, lambda s, c: on_stdin(treo, s, c))
    print("connecting to", sys.argv[1], flush=True)
    dev.ConnectProfile(SPP_UUID, reply_handler=lambda: None,
                       error_handler=lambda e: (print("connect failed:", e, flush=True), loop.quit()))
    try:
        loop.run()
    finally:
        mgr.UnregisterProfile(PROFILE_PATH)


if __name__ == "__main__":
    main()
