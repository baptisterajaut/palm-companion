/* Bluetooth serial link over BtLib sockets. See link.h.
 * Flow (sdk-5r3 Extensions/Bluetooth/BtLib.h): ACL link (BtLibLinkConnect, :325), SDP lookup of the
 * Serial Port channel (BtLibSdpGetServerChannelByUuid, :803), RFCOMM connect (BtLibSocketConnect, :631).
 * Sends go one at a time, below the socket MTU, each waiting for its SendComplete (:665-687). */
#include "link.h"
#include "app.h"

#define RX_CREDITS 8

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
	err = BtLibDiscoverSingleDevice(r, TR("Choose the phone", "Choisir le t\xe9l\xe9phone"), NULL, 0, addr, false, false);
	BtLibClose(r);
	return err;
}

static void CloseSockets(Link *l)
{
	if (l->sdpSock != -1)
		BtLibSocketClose(l->ref, l->sdpSock);
	if (l->rfSock != -1)
		BtLibSocketClose(l->ref, l->rfSock);
	l->sdpSock = l->rfSock = -1;
}

static void Fail(Link *l, Err err)
{
	if (l->state == LINK_FAILED || l->state == LINK_IDLE)
		return;
	l->lastErr = err ? err : btLibErrNoConnection;
	CloseSockets(l);
	l->state = LINK_FAILED;
	LinkFailed(l);
}

static void KickSend(Link *l)
{
	UInt16 n, i;
	Err err;

	if (l->state != LINK_OPEN || l->sendBusy || !l->txLen)
		return;
	n = l->txLen < l->mtu ? l->txLen : l->mtu;
	for (i = 0; i < n; i++)
		l->sending[i] = l->tx[(l->txHead + i) % LINK_TX_SIZE];
	err = BtLibSocketSend(l->ref, l->rfSock, l->sending, n);
	if (err == btLibErrPending || err == errNone) {
		l->txHead = (l->txHead + n) % LINK_TX_SIZE;
		l->txLen -= n;
		l->sendBusy = err == btLibErrPending;
		if (!l->sendBusy)
			KickSend(l);
	} else if (err != btLibErrBusy) {
		Fail(l, err);
	}
}

static void SocketEvent(BtLibSocketEventType *e, UInt32 refCon);

static void StartRfComm(Link *l, BtLibRfCommServerIdType channel)
{
	BtLibSocketConnectInfoType info;
	Err err;

	err = BtLibSocketCreate(l->ref, &l->rfSock, SocketEvent, (UInt32)l, btLibRfCommProtocol);
	if (err) {
		l->rfSock = -1;
		Fail(l, err);
		return;
	}
	MemSet(&info, sizeof(info), 0);
	info.remoteDeviceP = &l->peer;
	info.data.RfComm.remoteService = channel;
	info.data.RfComm.maxFrameSize = BT_RF_DEFAULT_FRAMESIZE;
	info.data.RfComm.advancedCredit = RX_CREDITS;
	err = BtLibSocketConnect(l->ref, l->rfSock, &info);
	if (err != btLibErrPending && err != errNone)
		Fail(l, err);
}

static void StartSdp(Link *l)
{
	BtLibSdpUuidType spp;
	Err err;

	err = BtLibSocketCreate(l->ref, &l->sdpSock, SocketEvent, (UInt32)l, btLibSdpProtocol);
	if (err) {
		l->sdpSock = -1;
		Fail(l, err);
		return;
	}
	/* by hand: the BtLibSdpUuidInitialize macro does not compile (BtLibTypes.h:643) */
	MemSet(&spp, sizeof(spp), 0);
	spp.size = btLibUuidSize16;
	spp.UUID[0] = 0x11; /* Serial Port service class, 0x1101 */
	spp.UUID[1] = 0x01;
	err = BtLibSdpGetServerChannelByUuid(l->ref, l->sdpSock, &l->peer, &spp, 1);
	if (err != btLibErrPending && err != errNone)
		Fail(l, err);
}

static void SocketEvent(BtLibSocketEventType *e, UInt32 refCon)
{
	Link *l = (Link *)refCon;
	UInt32 size = 0;
	BtLibRfCommServerIdType channel;

	switch (e->event) {
	case btLibSocketEventSdpGetServerChannelByUuid:
		if (e->status) {
			Fail(l, e->status);
			return;
		}
		channel = e->eventData.sdpByUuid.param.channel;
		BtLibSocketClose(l->ref, l->sdpSock);
		l->sdpSock = -1;
		StartRfComm(l, channel);
		break;
	case btLibSocketEventConnectedOutbound:
		if (e->status) {
			Fail(l, e->status);
			return;
		}
		BtLibSocketGetInfo(l->ref, l->rfSock, btLibSocketInfo_MaxTxSize, &size, sizeof(size));
		l->mtu = size && size < sizeof(l->sending) ? (UInt16)size : sizeof(l->sending);
		l->state = LINK_OPEN;
		LinkOpened(l);
		KickSend(l);
		break;
	case btLibSocketEventDisconnected:
		if (e->socket == l->rfSock)
			l->rfSock = -1; /* now invalid (BtLibTypes.h:1308) */
		Fail(l, e->status);
		break;
	case btLibSocketEventData:
		/* the data pointer is only valid during the callback (BtLibTypes.h:1388) */
		LinkReceived(l, e->eventData.data.data, e->eventData.data.dataLen);
		if (l->rfSock != -1)
			BtLibSocketAdvanceCredit(l->ref, l->rfSock, 1); /* one per frame keeps RX_CREDITS in flight */
		break;
	case btLibSocketEventSendComplete:
		l->sendBusy = false;
		if (e->status)
			Fail(l, e->status);
		else
			KickSend(l);
		break;
	default:
		break;
	}
}

static void ManagementEvent(BtLibManagementEventType *e, UInt32 refCon)
{
	Link *l = (Link *)refCon;

	switch (e->event) {
	case btLibManagementEventACLConnectOutbound:
		if (l->state != LINK_CONNECTING || l->sdpSock != -1 || l->rfSock != -1)
			break;
		/* the previous ACL link to the phone is still up (LinkStop leaves it): use it */
		if (e->status && e->status != btLibMeStatusMaxAclConnections)
			Fail(l, e->status);
		else
			StartSdp(l);
		break;
	case btLibManagementEventACLDisconnect:
		if (MemCmp(&e->eventData.bdAddr, &l->peer, sizeof(l->peer)) == 0)
			Fail(l, e->status);
		break;
	default:
		break;
	}
}

Err LinkOpenLib(Link *l)
{
	Err err;

	l->sdpSock = l->rfSock = -1;
	l->state = LINK_IDLE;
	if (l->libOpen)
		return errNone;
	err = OpenLib(&l->ref);
	if (err)
		return err;
	l->libOpen = true;
	BtLibRegisterManagementNotification(l->ref, ManagementEvent, (UInt32)l);
	return errNone;
}

void LinkCloseLib(Link *l)
{
	if (!l->libOpen)
		return;
	LinkStop(l);
	/* drop the ACL link too: left up, it seemed to keep OBEX pushes from reaching the Treo (BtLib.h:345) */
	BtLibLinkDisconnect(l->ref, &l->peer);
	BtLibUnregisterManagementNotification(l->ref, ManagementEvent);
	BtLibClose(l->ref);
	l->libOpen = false;
}

void LinkStart(Link *l, const BtLibDeviceAddressType *addr)
{
	Err err;

	if (l->state == LINK_CONNECTING || l->state == LINK_OPEN)
		return;
	CloseSockets(l);
	l->peer = *addr;
	l->txHead = l->txLen = 0;
	l->sendBusy = false;
	l->state = LINK_CONNECTING;
	if (!l->libOpen) {
		Fail(l, btLibErrNotOpen);
		return;
	}
	err = BtLibLinkConnect(l->ref, &l->peer);
	if (err == btLibErrAlreadyConnected || err == btLibMeStatusMaxAclConnections)
		StartSdp(l);
	else if (err != btLibErrPending && err != errNone)
		Fail(l, err);
}

void LinkStop(Link *l)
{
	CloseSockets(l);
	l->state = LINK_IDLE;
}

Boolean LinkSend(Link *l, const void *buf, UInt16 len)
{
	const UInt8 *b = buf;
	UInt16 i;

	if (l->state != LINK_OPEN)
		return false;
	if (l->txLen + len > LINK_TX_SIZE)
		return true; /* dropped, see LINK_TX_SIZE */
	for (i = 0; i < len; i++)
		l->tx[(l->txHead + l->txLen + i) % LINK_TX_SIZE] = b[i];
	l->txLen += len;
	KickSend(l);
	return true;
}

Boolean LinkPoll(Link *l)
{
	(void)l;
	return false;
}
