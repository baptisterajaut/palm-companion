/* Bluetooth serial link to the phone, through BtLib sockets: no system UI, event driven.
 * No globals: the engine (engine.c) keeps a Link in its state chunk and the callbacks find it through refCon,
 * so the link keeps working after the app has exited. BtLib callbacks run from whatever app's event loop is
 * turning (SysHandleEvent), ours or another one. */
#ifndef LINK_H
#define LINK_H

#include <PalmOS.h>
#include <BtLib.h>

enum { LINK_IDLE = 0, LINK_CONNECTING, LINK_OPEN, LINK_FAILED };

#define LINK_TX_SIZE 4096 /* CBA: lines past this are dropped; unacked actions are resent on the next session */

typedef struct {
	UInt16 ref;                   /* BtLib refNum */
	Boolean libOpen;
	UInt8 state;                  /* LINK_* */
	Err lastErr;
	BtLibDeviceAddressType peer;
	BtLibSocketRef sdpSock, rfSock;
	UInt16 txHead, txLen, mtu;
	Boolean sendBusy;
	UInt8 pad;
	UInt8 sending[BT_RF_DEFAULT_FRAMESIZE]; /* must stay put until SendComplete */
	UInt8 tx[LINK_TX_SIZE];
} Link;

typedef struct {
	BtLibDeviceAddressType addr;
	Char name[32];
} LinkPeer;

/* Devices already paired with the Palm (its trusted device list). Returns how many were written. */
UInt16 LinkTrusted(LinkPeer *peers, UInt16 max);
/* Lets the user pick a nearby device (system dialog; the phone must be discoverable). */
Err LinkDiscover(BtLibDeviceAddressType *addr);

/* Opens BtLib for this link. l must not move until LinkCloseLib. */
Err LinkOpenLib(Link *l);
void LinkCloseLib(Link *l);
/* Starts connecting to the phone's serial port service; the hooks below tell how it goes. */
void LinkStart(Link *l, const BtLibDeviceAddressType *addr);
/* Closes the sockets; back to LINK_IDLE. The ACL link stays up for the next LinkStart (LinkCloseLib drops it). */
void LinkStop(Link *l);
/* Queues bytes for the phone. False if the link is not open. */
Boolean LinkSend(Link *l, const void *buf, UInt16 len);
/* Emulator stand-in only (test/fake_link.c): feeds its canned data. True: call again soon. */
Boolean LinkPoll(Link *l);

/* Hooks, implemented by the engine. They run in BtLib callbacks. */
void LinkOpened(Link *l);
void LinkFailed(Link *l);     /* l->lastErr tells why; state is LINK_FAILED */
void LinkReceived(Link *l, const UInt8 *data, UInt16 len);

#endif
