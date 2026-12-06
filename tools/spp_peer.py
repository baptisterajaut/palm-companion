"""Phase 0 test peer: a Bluetooth serial (SPP) server on the PC, standing in for the phone.

Registers an SPP service with BlueZ (ProfileManager1), so a Palm-side client such as BtSerial
finds it by SDP. On connection it sends one probe line, then logs every received chunk as hex
plus a cp1252 reading, and echoes it back.

Probe bytes, to tell the Palm charset apart from Latin-1 and UTF-8:
  E9 E8 E0 E7   -> é è à ç in both cp1252 and Latin-1 (8-bit vs UTF-8 only)
  80 9C 92      -> € œ ’ in cp1252, control codes in Latin-1 (discriminates the two)

Usage: python3 -I spp_peer.py [channel]   (Ctrl-C to stop)
"""
import os
import sys

import dbus
import dbus.mainloop.glib
import dbus.service
from gi.repository import GLib

SPP_UUID = "00001101-0000-1000-8000-00805f9b34fb"
PROFILE_PATH = "/palmcompanion/spp"
CHANNEL = int(sys.argv[1]) if len(sys.argv) > 1 else 22  # CBA: fixed channel, pick another if taken
PROBE = b"PROBE 8bit:\xe9\xe8\xe0\xe7 cp1252:\x80\x9c\x92 END\r\n"


def show(direction, data):
    print("%s %s | %s" % (direction, data.hex(" "), data.decode("cp1252", "replace").rstrip("\r\n")),
          flush=True)


class SppProfile(dbus.service.Object):
    def __init__(self, bus):
        super().__init__(bus, PROFILE_PATH)
        self.fds = []

    @dbus.service.method("org.bluez.Profile1", in_signature="", out_signature="")
    def Release(self):
        print("profile released by bluetoothd", flush=True)

    @dbus.service.method("org.bluez.Profile1", in_signature="oha{sv}", out_signature="")
    def NewConnection(self, device, fd, props):
        fd = fd.take()
        self.fds.append(fd)
        print("connected:", device, flush=True)
        os.write(fd, PROBE)
        show(">>", PROBE)
        GLib.io_add_watch(fd, GLib.IO_IN | GLib.IO_HUP | GLib.IO_ERR, self.on_data)

    @dbus.service.method("org.bluez.Profile1", in_signature="o", out_signature="")
    def RequestDisconnection(self, device):
        print("disconnect requested:", device, flush=True)

    def on_data(self, fd, cond):
        data = os.read(fd, 1024) if cond & GLib.IO_IN else b""
        if not data:
            print("disconnected", flush=True)
            os.close(fd)
            self.fds.remove(fd)
            return False
        show("<<", data)
        os.write(fd, data)  # echo back so the Palm side sees its own bytes round-trip
        return True


def main():
    dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
    bus = dbus.SystemBus()
    profile = SppProfile(bus)
    manager = dbus.Interface(bus.get_object("org.bluez", "/org/bluez"), "org.bluez.ProfileManager1")
    manager.RegisterProfile(PROFILE_PATH, SPP_UUID, {
        "Name": "Palm Companion SPP",
        "Role": "server",
        "Channel": dbus.UInt16(CHANNEL),
        "RequireAuthentication": True,
    })
    print("SPP server registered on RFCOMM channel %d, waiting for the Palm..." % CHANNEL, flush=True)
    try:
        GLib.MainLoop().run()
    except KeyboardInterrupt:
        pass
    finally:
        manager.UnregisterProfile(PROFILE_PATH)


if __name__ == "__main__":
    main()
