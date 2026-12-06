/* Conversation threads, computed from the history (store.h): one thread per app + conversation, or app + sender
 * when the notification has no conversation. UI only (it may use globals). */
#ifndef THREAD_H
#define THREAD_H

#include "store.h"

#define THREAD_MAX 100 /* CBA: threads listed; older ones are not shown. A paged list if it ever matters */
#define THREAD_MSG_MAX 50 /* CBA: messages shown in a thread, newest kept */

typedef struct {
	UInt32 key;      /* ThreadKey of its notifications */
	UInt16 newest;   /* store index of its newest notification */
	UInt16 unread;   /* still on the phone and not opened */
	Boolean active;  /* one of them is still on the phone */
	UInt8 pad;
} Thread;

UInt32 ThreadKey(const NotifView *v);
/* Fills t with the threads, most recent first (the store is newest first). Returns how many. */
UInt16 ThreadsBuild(DmOpenRef db, Thread *t, UInt16 max);
/* Store indexes of the thread's notifications, newest first. Returns how many. */
UInt16 ThreadMembers(DmOpenRef db, UInt32 key, UInt16 *idx, UInt16 max);

#endif
