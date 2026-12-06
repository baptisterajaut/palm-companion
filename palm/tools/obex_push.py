"""Push one file to a Bluetooth device over OBEX Object Push (BlueZ obexd, session bus).
Usage: python3 -I obex_push.py <bdaddr> <file>
obexd runs its own SDP lookup on every push and reports any connection failure (page timeout, SDP,
RFCOMM) as "Unable to find service record" (BlueZ 5.88 obexd/client/bluetooth.c). On the Treo 650 that
means: wake it (screen on) before pushing, and don't retry blindly, failed attempts have hard-locked it.
Exit code 0 only when obexd reports the transfer "complete"."""
import os
import sys

import dbus
import dbus.mainloop.glib
from gi.repository import GLib

OBEX = "org.bluez.obex"
TIMEOUT_S = 90  # leaves time to accept the beam on the device

addr, path = sys.argv[1], os.path.abspath(sys.argv[2])
dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
bus = dbus.SessionBus()
client = dbus.Interface(bus.get_object(OBEX, "/org/bluez/obex"), "org.bluez.obex.Client1")
loop = GLib.MainLoop()
result = {"status": "timeout"}


def on_props(iface, changed, invalidated, path=None):
    if iface != "org.bluez.obex.Transfer1" or "Status" not in changed:
        return
    status = str(changed["Status"])
    print("status", status, flush=True)
    if status in ("complete", "error"):
        result["status"] = status
        loop.quit()


session = client.CreateSession(addr, {"Target": "opp"})
try:
    opp = dbus.Interface(bus.get_object(OBEX, session), "org.bluez.obex.ObjectPush1")
    # Subscribe before SendFile so a fast transfer cannot finish unseen.
    bus.add_signal_receiver(on_props, "PropertiesChanged", "org.freedesktop.DBus.Properties",
                            OBEX, path_keyword="path")
    transfer, props = opp.SendFile(path)
    print("transfer", transfer, "status", props.get("Status"), flush=True)
    GLib.timeout_add_seconds(TIMEOUT_S, loop.quit)
    loop.run()
finally:
    client.RemoveSession(session)
print("final", result["status"], flush=True)
sys.exit(0 if result["status"] == "complete" else 1)
