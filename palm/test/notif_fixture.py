"""Writes a PalmCompanion-Notif PDB with sample notifications, to check the app's screens in the
emulator without Bluetooth. Record layout: src/store.h (NotifHdr, then 4 NUL-terminated cp1252 strings),
database version STORE_VERSION (src/store.c).

Usage: python3 -I notif_fixture.py <out.pdb>
Install it before the app has created its own database (the emulator will not overwrite a database).
"""
import struct
import sys
import time

PALM_EPOCH = 2082844800  # 1904-01-01 to 1970-01-01
NF_REPLY, NF_ACTIVE, NF_READ = 1, 2, 4

now = int(time.time())
SAMPLES = [  # id, app, conversation, sender, age (s), flags, body; newest first
    (105, "Signal", "Famille", "Maman", 60, NF_REPLY | NF_ACTIVE,
     "Tu viens dimanche ? On fait une raclette, apporte du vin s'il te plaît."),
    (104, "Signal", "Famille", "Papa", 300, NF_REPLY | NF_ACTIVE, "Oui viens !"),
    (103, "Gmail", "", "La Poste", 3600, NF_ACTIVE,
     "Votre colis est en route.\nLivraison prévue demain entre 9h et 13h. Suivi : 6A123456789."),
    (102, "SMS", "", "06 12 34 56 78", 7200, NF_REPLY | NF_ACTIVE | NF_READ, "Ok pour 18h, à tout'"),
    (101, "Calendrier", "", "Rappel", 90000, 0, "Dentiste — 14:30 — 12 rue de la Paix"),
]


THREADS = {"Famille": 77}  # conversation -> the phone's thread id (fake_link.c uses the same); others 0
STORE_VERSION = 1


def record(nid, app, conv, sender, age, flags, body):
    hdr = struct.pack(">IIIBB", nid, now - age, THREADS.get(conv, 0), flags, 0)
    return hdr + b"".join(s.encode("cp1252") + b"\0" for s in (app, conv, sender, body))


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    recs = [record(*s) for s in SAMPLES]
    t = now + PALM_EPOCH
    head = struct.pack(">32sHHIIIIII4s4sIIH", b"PalmCompanion-Notif", 0, STORE_VERSION, t, t, 0, 0, 0, 0,
                       b"Noti", b"PaPa", len(recs) + 1, 0, len(recs))
    off = len(head) + 8 * len(recs) + 2
    index = b""
    for i, r in enumerate(recs):
        index += struct.pack(">IB3s", off, 0, (i + 1).to_bytes(3, "big"))
        off += len(r)
    with open(sys.argv[1], "wb") as f:
        f.write(head + index + b"\0\0" + b"".join(recs))


if __name__ == "__main__":
    main()
