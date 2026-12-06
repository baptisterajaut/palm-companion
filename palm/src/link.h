/* Bluetooth serial link to the phone, through the Palm OS RFCOMM virtual serial driver. */
#ifndef LINK_H
#define LINK_H

#include <PalmOS.h>
#include <BtLib.h>

typedef struct {
	BtLibDeviceAddressType addr;
	Char name[32];
} LinkPeer;

/* Devices already paired with the Palm (its trusted device list). Returns how many were written. */
UInt16 LinkTrusted(LinkPeer *peers, UInt16 max);
/* Lets the user pick a nearby device (system dialog; the phone must be discoverable). */
Err LinkDiscover(BtLibDeviceAddressType *addr);
/* Connects to the phone's serial port service. Blocks behind a system progress dialog. */
Err LinkOpen(const BtLibDeviceAddressType *addr);
void LinkClose(void);
Boolean LinkIsOpen(void);
/* Reads what has arrived, without waiting. Returns the byte count, or -1 if the link dropped. */
Int32 LinkRead(void *buf, UInt32 cap);
Boolean LinkSend(const void *buf, UInt32 len);
/* Why the last read or send failed: Serial Manager error and serLineError* flags (SerialMgr.h). */
void LinkLastError(Err *err, UInt16 *lineErrs);

#endif
