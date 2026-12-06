/* Notification history in a PDB. See store.h. */
#include "store.h"
#include "app.h"

#define DB_NAME  "PalmCompanion-Notif"
#define DB_TYPE  'Noti'
#define STORE_MAX 2000 /* CBA: history kept whole up to here, then the oldest goes; an archive if it ever matters */
#define SEEN_MAX 128   /* CBA: active notifications tracked per dump; past it, nothing gets deactivated */

static DmOpenRef db;
static UInt32 seen[SEEN_MAX];
static UInt16 seenCount;
static Boolean seenOverflow;

Err StoreOpen(void)
{
	Err err;

	db = DmOpenDatabaseByTypeCreator(DB_TYPE, appCreator, dmModeReadWrite);
	if (db)
		return errNone;
	err = DmCreateDatabase(0, DB_NAME, appCreator, DB_TYPE, false);
	if (err)
		return err;
	db = DmOpenDatabaseByTypeCreator(DB_TYPE, appCreator, dmModeReadWrite);
	return db ? errNone : DmGetLastErr();
}

void StoreClose(void)
{
	if (db)
		DmCloseDatabase(db);
	db = NULL;
}

UInt16 StoreCount(void)
{
	return db ? DmNumRecords(db) : 0;
}

void StoreView(const void *p, NotifView *v)
{
	const Char *s = (const Char *)p + sizeof(NotifHdr);

	v->hdr = (const NotifHdr *)p;
	v->app = s;
	s += StrLen(s) + 1;
	v->conversation = s;
	s += StrLen(s) + 1;
	v->sender = s;
	s += StrLen(s) + 1;
	v->body = s;
}

MemHandle StoreLock(UInt16 index, NotifView *v)
{
	MemHandle h = DmQueryRecord(db, index);

	if (h)
		StoreView(MemHandleLock(h), v);
	return h;
}

MemHandle StoreCopy(UInt16 index)
{
	MemHandle src = DmQueryRecord(db, index), dst;
	UInt32 size;

	if (!src)
		return NULL;
	size = MemHandleSize(src);
	dst = MemHandleNew(size);
	if (dst) {
		MemMove(MemHandleLock(dst), MemHandleLock(src), size);
		MemHandleUnlock(src);
		MemHandleUnlock(dst);
	}
	return dst;
}

static UInt32 headerAt(UInt16 index, NotifHdr *hdr)
{
	MemHandle h = DmQueryRecord(db, index);

	MemMove(hdr, MemHandleLock(h), sizeof(*hdr));
	MemHandleUnlock(h);
	return hdr->id;
}

/* CBA: linear scans; fine for a few thousand records, an id index if it ever crawls. */
UInt16 StoreFind(UInt32 id)
{
	UInt16 i, n = StoreCount();
	NotifHdr hdr;

	for (i = 0; i < n; i++)
		if (headerAt(i, &hdr) == id)
			return i;
	return STORE_NONE;
}

static void markSeen(UInt32 id)
{
	if (seenCount < SEEN_MAX)
		seen[seenCount++] = id;
	else
		seenOverflow = true;
}

void StorePut(UInt32 id, const Char *app, const Char *conversation, const Char *sender, UInt32 posted,
              Boolean canReply, const Char *body)
{
	UInt16 la = StrLen(app) + 1, lc = StrLen(conversation) + 1, ls = StrLen(sender) + 1, lb = StrLen(body) + 1;
	UInt32 size = sizeof(NotifHdr) + la + lc + ls + lb, off;
	UInt16 index = StoreFind(id), n;
	NotifHdr hdr;
	MemHandle h;
	void *p;

	if (!db)
		return;
	markSeen(id);
	hdr.flags = 0;
	if (index != STORE_NONE) {
		headerAt(index, &hdr); /* keep NF_READ */
		h = DmResizeRecord(db, index, size);
		if (h)
			h = DmGetRecord(db, index);
	} else {
		/* insert before the first older notification: newest first */
		n = StoreCount();
		for (index = 0; index < n; index++) {
			headerAt(index, &hdr);
			if (hdr.posted <= posted)
				break;
		}
		hdr.flags = 0;
		h = DmNewRecord(db, &index, size);
	}
	if (!h)
		return; /* CBA: storage full drops the notification silently */
	hdr.id = id;
	hdr.posted = posted;
	hdr.flags = (UInt8)((hdr.flags & NF_READ) | NF_ACTIVE | (canReply ? NF_REPLY : 0));
	hdr.pad = 0;
	p = MemHandleLock(h);
	DmWrite(p, 0, &hdr, sizeof(hdr));
	off = sizeof(hdr);
	DmWrite(p, off, app, la);
	off += la;
	DmWrite(p, off, conversation, lc);
	off += lc;
	DmWrite(p, off, sender, ls);
	off += ls;
	DmWrite(p, off, body, lb);
	MemHandleUnlock(h);
	DmReleaseRecord(db, index, true);

	while (StoreCount() > STORE_MAX)
		DmRemoveRecord(db, StoreCount() - 1);
}

static void setFlagAt(UInt16 index, UInt8 flag, Boolean on)
{
	NotifHdr hdr;
	MemHandle h;

	headerAt(index, &hdr);
	if (((hdr.flags & flag) != 0) == on)
		return;
	hdr.flags = (UInt8)(on ? hdr.flags | flag : hdr.flags & ~flag);
	h = DmGetRecord(db, index);
	DmWrite(MemHandleLock(h), 0, &hdr, sizeof(hdr));
	MemHandleUnlock(h);
	DmReleaseRecord(db, index, true);
}

void StoreSetFlag(UInt32 id, UInt8 flag, Boolean on)
{
	UInt16 index = StoreFind(id);

	if (index != STORE_NONE)
		setFlagAt(index, flag, on);
}

void StoreDumpBegin(void)
{
	seenCount = 0;
	seenOverflow = false;
}

void StoreDumpEnd(void)
{
	UInt16 i, j, n = StoreCount();
	NotifHdr hdr;

	if (seenOverflow)
		return;
	for (i = 0; i < n; i++) {
		headerAt(i, &hdr);
		if (!(hdr.flags & NF_ACTIVE))
			continue;
		for (j = 0; j < seenCount && seen[j] != hdr.id; j++)
			;
		if (j == seenCount)
			setFlagAt(i, NF_ACTIVE, false);
	}
}
