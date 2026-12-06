/* Conversation threads. See thread.h. */
#include "thread.h"

/* The phone's conversation id; without one, djb2 over app, NUL, conversation (or sender). CBA: a hash
 * collision merges two threads; 32 bits makes it unlikely at a few hundred threads. */
UInt32 ThreadKey(const NotifView *v)
{
	UInt32 h = 5381;
	const Char *s;

	if (v->hdr->thread)
		return v->hdr->thread;
	for (s = v->app; *s; s++)
		h = h * 33 + (UInt8)*s;
	h = h * 33;
	for (s = *v->conversation ? v->conversation : v->sender; *s; s++)
		h = h * 33 + (UInt8)*s;
	return h;
}

/* CBA: full scan of the history on every refresh (up to STORE_MAX records); an index if it gets slow. */
UInt16 ThreadsBuild(DmOpenRef db, const Char *app, Thread *t, UInt16 max)
{
	UInt16 i, j, n = 0, count = StoreCount(db);
	NotifView v;
	MemHandle h;
	UInt32 key;
	Boolean active, unread;

	for (i = 0; i < count; i++) {
		h = StoreLock(db, i, &v);
		if (!h)
			continue;
		if (*app && StrCompare(app, v.app) != 0) {
			MemHandleUnlock(h);
			continue;
		}
		key = ThreadKey(&v);
		active = (v.hdr->flags & NF_ACTIVE) != 0;
		unread = active && !(v.hdr->flags & NF_READ);
		MemHandleUnlock(h);
		for (j = 0; j < n && t[j].key != key; j++)
			;
		if (j == n) {
			if (n == max)
				continue;
			t[n].key = key;
			t[n].newest = i;
			t[n].unread = 0;
			t[n].active = false;
			n++;
		}
		if (active)
			t[j].active = true;
		if (unread)
			t[j].unread++;
	}
	return n;
}

UInt16 ThreadMembers(DmOpenRef db, UInt32 key, UInt16 *idx, UInt16 max)
{
	UInt16 i, n = 0, count = StoreCount(db);
	NotifView v;
	MemHandle h;

	for (i = 0; i < count && n < max; i++) {
		h = StoreLock(db, i, &v);
		if (!h)
			continue;
		if (ThreadKey(&v) == key)
			idx[n++] = i;
		MemHandleUnlock(h);
	}
	return n;
}

UInt16 ThreadApps(DmOpenRef db, AppTab *tabs, UInt16 max)
{
	UInt16 i, j, n = 0, count = StoreCount(db);
	NotifView v;
	MemHandle h;
	Boolean unread;

	for (i = 0; i < count; i++) {
		h = StoreLock(db, i, &v);
		if (!h)
			continue;
		unread = (v.hdr->flags & NF_ACTIVE) && !(v.hdr->flags & NF_READ);
		for (j = 0; j < n && StrCompare(tabs[j].app, v.app) != 0; j++)
			;
		if (j == n && n < max) {
			StrNCopy(tabs[n].app, v.app, sizeof(tabs[n].app) - 1);
			tabs[n].app[sizeof(tabs[n].app) - 1] = 0;
			tabs[n].unread = 0;
			n++;
		}
		if (j < n && unread)
			tabs[j].unread++;
		MemHandleUnlock(h);
	}
	return n;
}
