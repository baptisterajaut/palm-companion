/* Notification history: one PDB record per notification, newest posted first. */
#ifndef STORE_H
#define STORE_H

#include <PalmOS.h>

#define NF_REPLY  0x01 /* quick reply possible */
#define NF_ACTIVE 0x02 /* still on the phone */
#define NF_READ   0x04 /* opened on the Palm */

#define STORE_NONE 0xFFFF

/* Record layout: this header, then app, conversation, sender and body, each NUL-terminated. */
typedef struct {
	UInt32 id;
	UInt32 posted; /* Unix time, UTC */
	UInt8 flags;   /* NF_* */
	UInt8 pad;
} NotifHdr;

/* Pointers into a locked record (StoreLock) or a copy of one. */
typedef struct {
	const NotifHdr *hdr;
	const Char *app, *conversation, *sender, *body;
} NotifView;

Err StoreOpen(void);
void StoreClose(void);
UInt16 StoreCount(void);
UInt16 StoreFind(UInt32 id); /* index, or STORE_NONE */
/* Locks record index and fills v. Unlock with MemHandleUnlock on the result. */
MemHandle StoreLock(UInt16 index, NotifView *v);
/* Fills v from a record image (header + strings) at p. */
void StoreView(const void *p, NotifView *v);
/* Copy of record index in a new unlocked handle, for a form to keep while the store changes. */
MemHandle StoreCopy(UInt16 index);

void StorePut(UInt32 id, const Char *app, const Char *conversation, const Char *sender, UInt32 posted,
              Boolean canReply, const Char *body);
void StoreSetFlag(UInt32 id, UInt8 flag, Boolean on);

/* State dump: notifications not received between these calls are no longer active on the phone. */
void StoreDumpBegin(void);
void StoreDumpEnd(void);

#endif
