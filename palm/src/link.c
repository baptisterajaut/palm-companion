/* Bluetooth serial link over BtLib sockets. See link.h.
 * Flow (sdk-5r3 Extensions/Bluetooth/BtLib.h): ACL link (BtLibLinkConnect, :325), SDP lookup of the
 * Serial Port channel (BtLibSdpGetServerChannelByUuid, :803), RFCOMM connect (BtLibSocketConnect, :631).
 * Sends go one at a time, below the socket MTU, each waiting for its SendComplete (:665-687). */
#include "link.h"

#define RX_SIZE 2048   /* > credits in flight (RX_CREDITS frames of BT_RF_DEFAULT_FRAMESIZE) */
#define TX_SIZE 8192   /* CBA: lines past this are dropped; unacked actions are resent on the next session */
#define RX_CREDITS 8

static UInt16 ref;
static Boolean libOpen;
static BtLibDeviceAddressType peer;
static BtLibSocketRef sdpSock = -1, rfSock = -1;
static UInt8 state;
static Err lastErr;

static UInt8 rx[RX_SIZE];
static UInt16 rxHead, rxLen;
static UInt8 tx[TX_SIZE];
static UInt16 txHead, txLen;
static UInt8 sending[BT_RF_DEFAULT_FRAMESIZE]; /* must stay put until SendComplete */
static Boolean sendBusy;
static UInt16 mtu;

static Err OpenLib(UInt16 *r)
{
	Err err = SysLibFind(btLibName, r);

	if (err)
		err = SysLibLoad(sysFileTLibrary, sysFileCBtLib, r);
	if (err)
		return err;
	err = BtLibOpen(*r, false);
	return err == btLibErrAlreadyOpen ? errNone : err; /* still needs its BtLibClose (BtLib.h:67-69) */
}

UInt16 LinkTrusted(LinkPeer *peers, UInt16 max)
{
	UInt16 r, i, n = 0, total;

	if (OpenLib(&r))
		return 0;
	total = BtLibSecurityNumTrustedDeviceRecords(r, true);
	for (i = 0; i < total && n < max; i++) {
		peers[n].name[0] = 0;
		if (BtLibSecurityGetTrustedDeviceRecordInfo(r, i, &peers[n].addr, peers[n].name,
		                                            sizeof(peers[n].name), NULL, NULL, NULL) == errNone)
			n++;
	}
	BtLibClose(r);
	return n;
}

Err LinkDiscover(BtLibDeviceAddressType *addr)
{
	UInt16 r;
	Err err = OpenLib(&r);

	if (err)
		return err;
	err = BtLibDiscoverSingleDevice(r, "Choisir le t\xe9l\xe9phone", NULL, 0, addr, false, false);
	BtLibClose(r);
	return err;
}

static void CloseSockets(void)
{
	if (sdpSock != -1)
		BtLibSocketClose(ref, sdpSock);
	if (rfSock != -1)
		BtLibSocketClose(ref, rfSock);
	sdpSock = rfSock = -1;
}

static void Fail(Err err)
{
	if (state == LINK_FAILED || state == LINK_IDLE)
		return;
	lastErr = err ? err : btLibErrNoConnection;
	CloseSockets();
	state = LINK_FAILED;
}

static void KickSend(void)
{
	UInt16 n, i;
	Err err;

	if (state != LINK_OPEN || sendBusy || !txLen)
		return;
	n = txLen < mtu ? txLen : mtu;
	for (i = 0; i < n; i++)
		sending[i] = tx[(txHead + i) % TX_SIZE];
	err = BtLibSocketSend(ref, rfSock, sending, n);
	if (err == btLibErrPending || err == errNone) {
		txHead = (txHead + n) % TX_SIZE;
		txLen -= n;
		sendBusy = err == btLibErrPending;
		if (!sendBusy)
			KickSend();
	} else if (err != btLibErrBusy) {
		Fail(err);
	}
}

static void SocketEvent(BtLibSocketEventType *e, UInt32 refCon);

static void StartRfComm(BtLibRfCommServerIdType channel)
{
	BtLibSocketConnectInfoType info;
	Err err;

	err = BtLibSocketCreate(ref, &rfSock, SocketEvent, 0, btLibRfCommProtocol);
	if (err) {
		rfSock = -1;
		Fail(err);
		return;
	}
	MemSet(&info, sizeof(info), 0);
	info.remoteDeviceP = &peer;
	info.data.RfComm.remoteService = channel;
	info.data.RfComm.maxFrameSize = BT_RF_DEFAULT_FRAMESIZE;
	info.data.RfComm.advancedCredit = RX_CREDITS;
	err = BtLibSocketConnect(ref, rfSock, &info);
	if (err != btLibErrPending && err != errNone)
		Fail(err);
}

static void StartSdp(void)
{
	BtLibSdpUuidType spp;
	Err err;

	err = BtLibSocketCreate(ref, &sdpSock, SocketEvent, 0, btLibSdpProtocol);
	if (err) {
		sdpSock = -1;
		Fail(err);
		return;
	}
	/* by hand: the BtLibSdpUuidInitialize macro does not compile (BtLibTypes.h:643) */
	MemSet(&spp, sizeof(spp), 0);
	spp.size = btLibUuidSize16;
	spp.UUID[0] = 0x11; /* Serial Port service class, 0x1101 */
	spp.UUID[1] = 0x01;
	err = BtLibSdpGetServerChannelByUuid(ref, sdpSock, &peer, &spp, 1);
	if (err != btLibErrPending && err != errNone)
		Fail(err);
}

static void SocketEvent(BtLibSocketEventType *e, UInt32 refCon)
{
	UInt32 size = 0;
	UInt16 i, at;
	BtLibRfCommServerIdType channel;

	(void)refCon;
	switch (e->event) {
	case btLibSocketEventSdpGetServerChannelByUuid:
		if (e->status) {
			Fail(e->status);
			return;
		}
		channel = e->eventData.sdpByUuid.param.channel;
		BtLibSocketClose(ref, sdpSock);
		sdpSock = -1;
		StartRfComm(channel);
		break;
	case btLibSocketEventConnectedOutbound:
		if (e->status) {
			Fail(e->status);
			return;
		}
		BtLibSocketGetInfo(ref, rfSock, btLibSocketInfo_MaxTxSize, &size, sizeof(size));
		mtu = size && size < sizeof(sending) ? (UInt16)size : sizeof(sending);
		state = LINK_OPEN;
		KickSend();
		break;
	case btLibSocketEventDisconnected:
		if (e->socket == rfSock)
			rfSock = -1; /* now invalid (BtLibTypes.h:1308) */
		Fail(e->status);
		break;
	case btLibSocketEventData:
		/* the data pointer is only valid during the callback (BtLibTypes.h:1388) */
		for (i = 0; i < e->eventData.data.dataLen && rxLen < RX_SIZE; i++) {
			at = (rxHead + rxLen) % RX_SIZE;
			rx[at] = e->eventData.data.data[i];
			rxLen++;
		}
		BtLibSocketAdvanceCredit(ref, rfSock, 1); /* one credit per frame received keeps RX_CREDITS in flight */
		break;
	case btLibSocketEventSendComplete:
		sendBusy = false;
		if (e->status)
			Fail(e->status);
		else
			KickSend();
		break;
	default:
		break;
	}
}

static void ManagementEvent(BtLibManagementEventType *e, UInt32 refCon)
{
	(void)refCon;
	switch (e->event) {
	case btLibManagementEventACLConnectOutbound:
		if (state != LINK_CONNECTING || sdpSock != -1 || rfSock != -1)
			break;
		/* the previous ACL link to the phone is still up (LinkClose leaves it): use it */
		if (e->status && e->status != btLibMeStatusMaxAclConnections)
			Fail(e->status);
		else
			StartSdp();
		break;
	case btLibManagementEventACLDisconnect:
		if (MemCmp(&e->eventData.bdAddr, &peer, sizeof(peer)) == 0)
			Fail(e->status);
		break;
	default:
		break;
	}
}

Err LinkStart(const BtLibDeviceAddressType *addr)
{
	Err err;

	if (state == LINK_CONNECTING || state == LINK_OPEN)
		return errNone;
	LinkClose();
	err = OpenLib(&ref);
	if (err)
		return err;
	libOpen = true;
	BtLibRegisterManagementNotification(ref, ManagementEvent, 0);
	peer = *addr;
	rxHead = rxLen = txHead = txLen = 0;
	sendBusy = false;
	state = LINK_CONNECTING;
	err = BtLibLinkConnect(ref, &peer);
	if (err == btLibErrAlreadyConnected || err == btLibMeStatusMaxAclConnections)
		StartSdp();
	else if (err != btLibErrPending && err != errNone)
		Fail(err);
	return errNone;
}

UInt8 LinkState(void)
{
	return state;
}

Err LinkLastError(void)
{
	return lastErr;
}

void LinkClose(void)
{
	if (!libOpen)
		return;
	CloseSockets(); /* CBA: the ACL link is left to drop by itself once idle */
	BtLibUnregisterManagementNotification(ref, ManagementEvent);
	BtLibClose(ref);
	libOpen = false;
	state = LINK_IDLE;
}

Boolean LinkIsOpen(void)
{
	return state == LINK_OPEN;
}

UInt16 LinkRead(void *buf, UInt16 cap)
{
	UInt8 *b = buf;
	UInt16 n = 0;

	while (n < cap && rxLen) {
		b[n++] = rx[rxHead];
		rxHead = (rxHead + 1) % RX_SIZE;
		rxLen--;
	}
	return n;
}

Boolean LinkSend(const void *buf, UInt16 len)
{
	const UInt8 *b = buf;
	UInt16 i;

	if (state != LINK_OPEN)
		return false;
	if (txLen + len > TX_SIZE)
		return true; /* dropped, see TX_SIZE */
	for (i = 0; i < len; i++)
		tx[(txHead + txLen + i) % TX_SIZE] = b[i];
	txLen += len;
	KickSend();
	return true;
}
