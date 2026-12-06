/* Notification history in a PDB. See store.h. */
#include "store.h"
#include "app.h"

#define DB_NAME  "PalmCompanion-Notif"
#define DB_TYPE  'Noti'
#define STORE_MAX 2000 /* CBA: history kept whole up to here, then the oldest goes; an archive if it ever matters */
#define STORE_VERSION 1 /* record layout: 0 had no thread in NotifHdr */

DmOpenRef StoreOpen(void)
{
	DmOpenRef db = DmOpenDatabaseByTypeCreator(DB_TYPE, appCreator, dmModeReadWrite);
	LocalID id;
	UInt16 card, version = 0;

	if (!db && !DmCreateDatabase(0, DB_NAME, appCreator, DB_TYPE, false))
		db = DmOpenDatabaseByTypeCreator(DB_TYPE, appCreator, dmModeReadWrite);
	if (db && DmOpenDatabaseInfo(db, &id, NULL, NULL, &card, NULL) == errNone &&
	    DmDatabaseInfo(card, id, NULL, NULL, &version, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL) == errNone &&
	    version != STORE_VERSION) {
		StoreClear(db); /* CBA: no migration, the history is test data so far */
		version = STORE_VERSION;
		DmSetDatabaseInfo(card, id, NULL, NULL, &version, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
	}
	return db;
}

UInt16 StoreCount(DmOpenRef db)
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

MemHandle StoreLock(DmOpenRef db, UInt16 index, NotifView *v)
{
	MemHandle h = DmQueryRecord(db, index);

	if (h)
		StoreView(MemHandleLock(h), v);
	return h;
}

MemHandle StoreCopy(DmOpenRef db, UInt16 index)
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

static UInt32 headerAt(DmOpenRef db, UInt16 index, NotifHdr *hdr)
{
	MemHandle h = DmQueryRecord(db, index);

	MemMove(hdr, MemHandleLock(h), sizeof(*hdr));
	MemHandleUnlock(h);
	return hdr->id;
}

/* CBA: linear scans; fine for a few thousand records, an id index if it ever crawls. */
UInt16 StoreFind(DmOpenRef db, UInt32 id)
{
	UInt16 i, n = StoreCount(db);
	NotifHdr hdr;

	for (i = 0; i < n; i++)
		if (headerAt(db, i, &hdr) == id)
			return i;
	return STORE_NONE;
}

static void markSeen(StoreSeen *seen, UInt32 id)
{
	if (seen->count < SEEN_MAX)
		seen->ids[seen->count++] = id;
	else
		seen->overflow = true;
}

void StorePut(DmOpenRef db, StoreSeen *seen, UInt32 id, const Char *app, const Char *conversation,
              const Char *sender, UInt32 posted, UInt8 flags, UInt32 thread, const Char *body)
{
	UInt16 la = StrLen(app) + 1, lc = StrLen(conversation) + 1, ls = StrLen(sender) + 1, lb = StrLen(body) + 1;
	UInt32 size = sizeof(NotifHdr) + la + lc + ls + lb, off;
	UInt16 index = id ? StoreFind(db, id) : STORE_NONE, n; /* id 0: a local echo, always new */
	NotifHdr hdr;
	MemHandle h;
	void *p;
	UInt8 read = 0;

	if (!db)
		return;
	if (seen)
		markSeen(seen, id);
	if (index != STORE_NONE) {
		headerAt(db, index, &hdr);
		read = hdr.flags & NF_READ;
		if (hdr.posted != posted) { /* moved in time: reinsert to keep the store sorted */
			DmRemoveRecord(db, index);
			index = STORE_NONE;
		}
	}
	if (index != STORE_NONE) {
		h = DmResizeRecord(db, index, size);
		if (h)
			h = DmGetRecord(db, index);
	} else {
		/* insert before the first older notification: newest first */
		n = StoreCount(db);
		for (index = 0; index < n; index++) {
			headerAt(db, index, &hdr);
			if (hdr.posted <= posted)
				break;
		}
		h = DmNewRecord(db, &index, size);
	}
	if (!h)
		return; /* CBA: storage full drops the notification silently */
	hdr.id = id;
	hdr.posted = posted;
	hdr.thread = thread;
	if (flags & NF_MINE)
		hdr.flags = (UInt8)(NF_MINE | NF_READ | (id ? NF_ACTIVE : 0));
	else
		hdr.flags = (UInt8)(read | NF_ACTIVE | (flags & NF_REPLY));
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

	while (StoreCount(db) > STORE_MAX)
		DmRemoveRecord(db, StoreCount(db) - 1);
}

void StoreSetFlagAt(DmOpenRef db, UInt16 index, UInt8 flag, Boolean on)
{
	NotifHdr hdr;
	MemHandle h;

	headerAt(db, index, &hdr);
	if (((hdr.flags & flag) != 0) == on)
		return;
	hdr.flags = (UInt8)(on ? hdr.flags | flag : hdr.flags & ~flag);
	h = DmGetRecord(db, index);
	DmWrite(MemHandleLock(h), 0, &hdr, sizeof(hdr));
	MemHandleUnlock(h);
	DmReleaseRecord(db, index, true);
}

void StoreSetFlag(DmOpenRef db, UInt32 id, UInt8 flag, Boolean on)
{
	UInt16 index = StoreFind(db, id);

	if (index != STORE_NONE)
		StoreSetFlagAt(db, index, flag, on);
}

void StoreDumpBegin(StoreSeen *seen)
{
	seen->count = 0;
	seen->overflow = false;
}

void StoreDumpEnd(DmOpenRef db, StoreSeen *seen)
{
	UInt16 i, j, n = StoreCount(db);
	NotifHdr hdr;

	if (seen->overflow)
		return;
	for (i = 0; i < n; i++) {
		headerAt(db, i, &hdr);
		if (!(hdr.flags & NF_ACTIVE))
			continue;
		for (j = 0; j < seen->count && seen->ids[j] != hdr.id; j++)
			;
		if (j == seen->count)
			StoreSetFlagAt(db, i, NF_ACTIVE, false);
	}
}

void StoreRemoveAt(DmOpenRef db, UInt16 index)
{
	DmRemoveRecord(db, index);
}

void StoreClear(DmOpenRef db)
{
	while (StoreCount(db))
		DmRemoveRecord(db, StoreCount(db) - 1);
}

void StoreAddEcho(DmOpenRef db, const Char *app, const Char *conversation, const Char *sender, UInt32 posted,
                  UInt32 thread, const Char *body)
{
	StorePut(db, NULL, 0, app, conversation, sender, posted, NF_MINE, thread, body);
}

void StoreDropEcho(DmOpenRef db, const Char *app, const Char *conversation, UInt32 thread, const Char *body)
{
	UInt16 i;
	NotifView v;
	MemHandle h;
	Boolean same;

	for (i = 0; i < StoreCount(db); i++) {
		h = StoreLock(db, i, &v);
		if (!h)
			continue;
		same = v.hdr->id == 0 && (v.hdr->flags & NF_MINE) && StrCompare(v.body, body) == 0 &&
		       (thread ? v.hdr->thread == thread
		               : StrCompare(v.app, app) == 0 && StrCompare(v.conversation, conversation) == 0);
		MemHandleUnlock(h);
		if (same) {
			DmRemoveRecord(db, i);
			return;
		}
	}
}
