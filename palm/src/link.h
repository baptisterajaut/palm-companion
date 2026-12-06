/* Bluetooth serial link to the phone, through BtLib sockets: no system UI, event driven.
 * BtLib callbacks run while the app calls EvtGetEvent, so the event loop must keep turning (short timeout)
 * while the link is connecting or open. */
#ifndef LINK_H
#define LINK_H

#include <PalmOS.h>
#include <BtLib.h>

enum { LINK_IDLE = 0, LINK_CONNECTING, LINK_OPEN, LINK_FAILED };

typedef struct {
	BtLibDeviceAddressType addr;
	Char name[32];
} LinkPeer;

/* Devices already paired with the Palm (its trusted device list). Returns how many were written. */
UInt16 LinkTrusted(LinkPeer *peers, UInt16 max);
/* Lets the user pick a nearby device (system dialog; the phone must be discoverable). */
Err LinkDiscover(BtLibDeviceAddressType *addr);

/* Starts connecting to the phone's serial port service; LinkState() tells how it goes. */
Err LinkStart(const BtLibDeviceAddressType *addr);
UInt8 LinkState(void);
/* Why the link failed (BtLib error, BtLibTypes.h). */
Err LinkLastError(void);
/* Closes everything; back to LINK_IDLE. */
void LinkClose(void);
Boolean LinkIsOpen(void);
/* Copies what has arrived, without waiting. Returns the byte count. */
UInt16 LinkRead(void *buf, UInt16 cap);
/* Queues bytes for the phone. False if the link is not open. */
Boolean LinkSend(const void *buf, UInt16 len);

#endif
