/* Bluetooth serial link. See link.h.
 * SrmExtOpen with BtVdOpenParams runs the SDP lookup for the serial port UUID and the RFCOMM
 * connection itself (BtCommVdrv.h, sdk-5r3/include/Extensions/Bluetooth). */
#include <BtCommVdrv.h>

#include "link.h"

static UInt16 port;
static Boolean open_;
static Err lastErr;
static UInt16 lastLineErrs;

/* Records why the port failed (error code and serLineError* flags), then closes it. */
static void Fail(Err err)
{
	UInt32 status;

	lastErr = err;
	lastLineErrs = 0;
	SrmGetStatus(port, &status, &lastLineErrs);
	SrmClearErr(port);
	LinkClose();
}

void LinkLastError(Err *err, UInt16 *lineErrs)
{
	*err = lastErr;
	*lineErrs = lastLineErrs;
}

static Err OpenLib(UInt16 *ref)
{
	Err err = SysLibFind(btLibName, ref);

	if (err)
		err = SysLibLoad(sysFileTLibrary, sysFileCBtLib, ref);
	return err ? err : BtLibOpen(*ref, false);
}

UInt16 LinkTrusted(LinkPeer *peers, UInt16 max)
{
	UInt16 ref, i, n = 0, total;

	if (OpenLib(&ref))
		return 0;
	total = BtLibSecurityNumTrustedDeviceRecords(ref, true);
	for (i = 0; i < total && n < max; i++) {
		peers[n].name[0] = 0;
		if (BtLibSecurityGetTrustedDeviceRecordInfo(ref, i, &peers[n].addr, peers[n].name,
		                                            sizeof(peers[n].name), NULL, NULL, NULL) == errNone)
			n++;
	}
	BtLibClose(ref);
	return n;
}

Err LinkDiscover(BtLibDeviceAddressType *addr)
{
	UInt16 ref;
	Err err = OpenLib(&ref);

	if (err)
		return err;
	err = BtLibDiscoverSingleDevice(ref, "Choisir le t\xe9l\xe9phone", NULL, 0, addr, false, false);
	BtLibClose(ref);
	return err;
}

Err LinkOpen(const BtLibDeviceAddressType *addr)
{
	SrmOpenConfigType config;
	BtVdOpenParams bt;
	BtLibSdpUuidType spp;
	Err err;

	if (open_)
		return errNone;
	MemSet(&spp, sizeof(spp), 0);
	spp.size = btLibUuidSize16;
	spp.UUID[0] = 0x11; /* Serial Port service class, 0x1101 */
	spp.UUID[1] = 0x01;
	MemSet(&bt, sizeof(bt), 0);
	bt.role = btVdClient;
	bt.u.client.remoteDevAddr = *addr;
	bt.u.client.method = btVdUseUuidList;
	bt.u.client.u.uuidList.tab = &spp;
	bt.u.client.u.uuidList.len = 1;
	/* CBA: authentication and encryption left to the phone, whose server socket requires both. */
	MemSet(&config, sizeof(config), 0);
	config.drvrDataP = (MemPtr)&bt;
	config.drvrDataSize = sizeof(bt);
	err = SrmExtOpen(sysFileCVirtRfComm, &config, sizeof(config), &port);
	open_ = err == errNone;
	return err;
}

void LinkClose(void)
{
	if (open_)
		SrmClose(port);
	open_ = false;
}

Boolean LinkIsOpen(void)
{
	return open_;
}

Int32 LinkRead(void *buf, UInt32 cap)
{
	UInt32 avail = 0, n;
	Err err;

	if (!open_)
		return -1;
	err = SrmReceiveCheck(port, &avail);
	if (err) {
		Fail(err);
		return -1;
	}
	if (!avail)
		return 0;
	n = SrmReceive(port, buf, avail < cap ? avail : cap, 0, &err);
	if (err && err != serErrTimeOut) {
		Fail(err);
		return -1;
	}
	return (Int32)n;
}

Boolean LinkSend(const void *buf, UInt32 len)
{
	Err err = errNone;

	if (!open_)
		return false;
	SrmSend(port, buf, len, &err);
	if (err) {
		Fail(err);
		return false;
	}
	return true;
}
