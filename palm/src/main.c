/* Palm Companion: the phone's notifications on the Palm, with quick replies.
 * The work happens in the background engine (engine.h), which outlives the app; this is its UI.
 * Main form: status line and the conversation threads. Detail form: one thread, reply, dismiss.
 * 5-way: PalmOne's macros cover both the Treo (rocker chars) and palmOne (vchrNavChange) navigators, and fall
 * back to page up/down (palmOneNavigator.h:242-330). */
#include <PalmOS.h>
#include <palmOneNavigator.h>

#include "app.h"
#include "engine.h"
#include "resource.h"
#include "thread.h"

#define unixToPalm 2082844800UL /* seconds from 1904-01-01 to 1970-01-01 */

static Engine *gEng;            /* running (system-owned) or offline (ours) */
static DmOpenRef gDb;           /* the history, open while the app runs; the engine writes through it */
static UInt32 gSeenChanges;     /* gEng->changes last drawn */
static Char gNote[48];          /* replaces the status line until the next tap or key */
static Boolean gAutoConnect;    /* restart the engine once the main form is on screen */
static Thread gThreads[THREAD_MAX];
static UInt16 gThreadCount;
static UInt32 gThreadKey;       /* thread shown by DetailForm */
static MemHandle gThreadText;   /* its text, ours (not the field's) */
static UInt32 gReplyId;         /* newest notification of the thread that takes a reply, 0 if none */
static Char gHeadApp[32], gHeadWho[64];

static void *GetObject(FormType *frm, UInt16 id)
{
	return FrmGetObjectPtr(frm, FrmGetObjectIndex(frm, id));
}

/* Appends at most max bytes of src to dst. StrPrintF has no "%.30s". */
static void Cat(Char *dst, const Char *src, UInt16 max)
{
	UInt16 n = StrLen(dst);

	while (*src && max--)
		dst[n++] = *src++;
	dst[n] = 0;
}

static UInt16 LineLen(const Char *s)
{
	UInt16 n = 0;

	while (s[n] && s[n] != '\n' && s[n] != '\r')
		n++;
	return n;
}

/* "14:05" for today, the date otherwise. */
static void FormatWhen(UInt32 posted, Char *out)
{
	DateTimeType when, now;

	TimSecondsToDateTime(posted + unixToPalm + gEng->config.tzOffsetMin * 60, &when);
	TimSecondsToDateTime(TimGetSeconds(), &now);
	if (when.year == now.year && when.month == now.month && when.day == now.day)
		TimeToAscii((UInt8)when.hour, (UInt8)when.minute, (TimeFormatType)PrefGetPreference(prefTimeFormat), out);
	else
		DateToAscii((UInt8)when.month, (UInt8)when.day, (UInt16)when.year,
		            (DateFormatType)PrefGetPreference(prefDateFormat), out);
}

/* Who a thread is with: the conversation, else the sender, else the app. */
static const Char *ThreadName(const NotifView *v)
{
	return *v->conversation ? v->conversation : *v->sender ? v->sender : v->app;
}

/* ---- main form ---- */

static void StatusText(Char *s)
{
	if (gNote[0]) {
		StrCopy(s, gNote);
		return;
	}
	if (!gEng->config.hasPhone)
		StrCopy(s, "Aucun t\xe9l\xe9phone (Menu)");
	else if (!gEng->running)
		StrCopy(s, "D\xe9\x63onnect\xe9 (Menu)");
	else if (gEng->link.state == LINK_CONNECTING)
		StrCopy(s, "Connexion...");
	else if (gEng->link.state == LINK_OPEN)
		StrCopy(s, gEng->session.state == PC_SESSION_LIVE ? "Connect\xe9" : "Connect\xe9, synchronisation...");
	else
		StrPrintF(s, "Pas de liaison (%x)", gEng->link.lastErr);
	if (gEng->saved.count)
		StrPrintF(s + StrLen(s), ", %u en attente", gEng->saved.count);
}

static void DrawStatus(void)
{
	RectangleType r;
	Char s[64];

	if (FrmGetActiveFormID() != MainForm)
		return;
	StatusText(s);
	RctSetRectangle(&r, 0, 15, 160, 12);
	WinEraseRectangle(&r, 0);
	FntSetFont(stdFont);
	WinDrawTruncChars(s, StrLen(s), 2, 15, 156);
}

static void Note(const Char *s)
{
	StrNCopy(gNote, s, sizeof(gNote) - 1);
	gNote[sizeof(gNote) - 1] = 0;
	DrawStatus();
}

/* One thread: bullet if something unread, dash if still on the phone, who (unread count), last message, when. */
static void DrawRow(Int16 item, RectangleType *b, Char **unused)
{
	Thread *t = &gThreads[item];
	NotifView v;
	MemHandle h = StoreLock(gDb, t->newest, &v);
	Char when[longDateStrLength + 1], who[80];
	Coord x = b->topLeft.x, w = b->extent.x, ww;
	Boolean fresh = t->unread > 0;

	(void)unused;
	if (!h)
		return;
	FormatWhen(v.hdr->posted, when);
	FntSetFont(stdFont);
	ww = FntCharsWidth(when, StrLen(when));
	WinDrawChars(when, StrLen(when), x + w - ww, b->topLeft.y);
	w -= ww + 3;
	if (fresh)
		WinDrawChars("\x95", 1, x, b->topLeft.y);
	else if (t->active)
		WinDrawChars("-", 1, x + 1, b->topLeft.y);
	x += 7;
	w -= 7;
	who[0] = 0;
	Cat(who, ThreadName(&v), 40);
	if (t->unread > 1)
		StrPrintF(who + StrLen(who), " (%u)", t->unread);
	Cat(who, ": ", 2);
	FntSetFont(fresh ? boldFont : stdFont);
	ww = FntCharsWidth(who, StrLen(who));
	if (ww > w * 2 / 3)
		ww = w * 2 / 3;
	WinDrawTruncChars(who, StrLen(who), x, b->topLeft.y, ww);
	FntSetFont(stdFont);
	WinDrawTruncChars(v.body, LineLen(v.body), x + ww, b->topLeft.y, w - ww);
	MemHandleUnlock(h);
}

static void UpdateListScroll(FormType *frm)
{
	ListType *lst = GetObject(frm, MainList);
	Int16 vis = LstGetVisibleItems(lst), max = (Int16)gThreadCount > vis ? (Int16)gThreadCount - vis : 0;

	SclSetScrollBar(GetObject(frm, MainScroll), LstGetTopItem(lst), 0, max, vis > 1 ? vis - 1 : 1);
}

/* Rebuilds the threads; keeps the selected thread selected. */
static void RefreshList(Boolean draw)
{
	FormType *frm = FrmGetActiveForm();
	ListType *lst;
	Int16 sel, i;
	UInt32 key = 0;

	if (FrmGetActiveFormID() != MainForm)
		return;
	lst = GetObject(frm, MainList);
	sel = LstGetSelection(lst);
	if (sel != noListSelection && sel < (Int16)gThreadCount)
		key = gThreads[sel].key;
	gThreadCount = ThreadsBuild(gDb, gThreads, THREAD_MAX);
	LstSetListChoices(lst, NULL, (Int16)gThreadCount);
	sel = noListSelection;
	for (i = 0; key && i < (Int16)gThreadCount; i++)
		if (gThreads[i].key == key)
			sel = i;
	LstSetSelection(lst, sel);
	if (sel != noListSelection)
		LstMakeItemVisible(lst, sel);
	if (draw)
		LstDrawList(lst);
	UpdateListScroll(frm);
}

static void MoveSelection(FormType *frm, Int16 delta)
{
	ListType *lst = GetObject(frm, MainList);
	Int16 sel = LstGetSelection(lst);

	if (!gThreadCount)
		return;
	if (sel == noListSelection)
		sel = LstGetTopItem(lst);
	else
		sel += delta;
	if (sel < 0)
		sel = 0;
	if (sel >= (Int16)gThreadCount)
		sel = (Int16)gThreadCount - 1;
	LstSetSelection(lst, sel);
	LstMakeItemVisible(lst, sel);
	LstDrawList(lst);
	UpdateListScroll(frm);
}

/* ---- phone and engine ---- */

#define maxPeers 8
static LinkPeer gPeers[maxPeers];
static Char *gPeerNames[maxPeers + 1];

/* Picks the phone among the Palm's paired devices, or by a discovery as the last list entry. */
static Boolean PickPhone(void)
{
	UInt16 n = LinkTrusted(gPeers, maxPeers), i, button;
	Int16 sel = -1;
	FormType *frm, *prev = FrmGetActiveForm();
	ListType *lst;
	BtLibDeviceAddressType addr;

	if (n) {
		for (i = 0; i < n; i++)
			gPeerNames[i] = gPeers[i].name;
		gPeerNames[n] = "Rechercher...";
		frm = FrmInitForm(PhoneForm);
		FrmSetActiveForm(frm);
		lst = GetObject(frm, PhoneList);
		LstSetListChoices(lst, gPeerNames, (Int16)(n + 1));
		LstSetSelection(lst, 0);
		button = FrmDoDialog(frm);
		sel = LstGetSelection(lst);
		FrmDeleteForm(frm);
		FrmSetActiveForm(prev);
		if (button != PhoneOkBtn || sel < 0)
			return false;
	}
	if (sel >= 0 && sel < (Int16)n)
		addr = gPeers[sel].addr;
	else if (LinkDiscover(&addr) != errNone)
		return false;
	gEng->config.phone = addr;
	gEng->config.hasPhone = 1;
	EngineSaveConfig(gEng);
	return true;
}

/* Starts the engine: it connects in the background, with no dialog, and stays up once the app exits. */
static void Connect(void)
{
	Char msg[48];
	Err err;

	if (!gEng->config.hasPhone && !PickPhone())
		return;
	err = EngineStart(gEng);
	if (err) {
		StrPrintF(msg, "D\xe9marrage impossible (%x)", err);
		Note(msg);
	}
	DrawStatus();
}

static void Disconnect(void)
{
	EngineStop(gEng);
	DrawStatus();
}

/* ---- detail form: one thread ---- */

static void UpdateBodyScroll(FormType *frm)
{
	UInt16 pos, textH, fieldH;
	Int16 max;

	FldGetScrollValues(GetObject(frm, DetailBody), &pos, &textH, &fieldH);
	max = textH > fieldH ? (Int16)(textH - fieldH) : 0;
	SclSetScrollBar(GetObject(frm, DetailScroll), (Int16)pos, 0, max, (Int16)(fieldH > 1 ? fieldH - 1 : 1));
}

static void ScrollBody(FormType *frm, Int16 lines)
{
	FieldType *fld = GetObject(frm, DetailBody);

	if (lines < 0)
		FldScrollField(fld, (UInt16)-lines, winUp);
	else if (lines > 0)
		FldScrollField(fld, (UInt16)lines, winDown);
	UpdateBodyScroll(frm);
}

/* The thread's messages, oldest first, each under a "who, when" line, into gThreadText. Marks them read and
 * finds the notification a reply goes to. */
static void BuildThread(void)
{
	UInt16 idx[THREAD_MSG_MAX], n, i, size = 1;
	NotifView v;
	MemHandle h;
	Char *p, when[longDateStrLength + 1];

	n = ThreadMembers(gDb, gThreadKey, idx, THREAD_MSG_MAX);
	gReplyId = 0;
	for (i = 0; i < n; i++) {
		h = StoreLock(gDb, idx[i], &v);
		if (!h)
			continue;
		if (i == 0) {
			StrNCopy(gHeadApp, v.app, sizeof(gHeadApp) - 1);
			gHeadApp[sizeof(gHeadApp) - 1] = 0;
			StrNCopy(gHeadWho, ThreadName(&v), sizeof(gHeadWho) - 1);
			gHeadWho[sizeof(gHeadWho) - 1] = 0;
		}
		if (!gReplyId && (v.hdr->flags & NF_REPLY) && (v.hdr->flags & NF_ACTIVE))
			gReplyId = v.hdr->id;
		size += StrLen(v.sender) + longDateStrLength + 4 + StrLen(v.body) + 2;
		MemHandleUnlock(h);
	}
	if (gThreadText)
		MemHandleFree(gThreadText);
	gThreadText = MemHandleNew(size);
	if (!gThreadText)
		return;
	p = MemHandleLock(gThreadText);
	*p = 0;
	for (i = n; i-- > 0;) {
		h = StoreLock(gDb, idx[i], &v);
		if (!h)
			continue;
		FormatWhen(v.hdr->posted, when);
		StrCat(p, *v.sender ? v.sender : v.app);
		StrCat(p, ", ");
		StrCat(p, when);
		StrCat(p, "\n");
		StrCat(p, v.body);
		StrCat(p, i ? "\n\n" : "");
		MemHandleUnlock(h);
		StoreSetFlagAt(gDb, idx[i], NF_READ, true); /* same index: flags do not reorder the store */
	}
	MemHandleUnlock(gThreadText);
}

static void DrawThreadHeader(void)
{
	RectangleType r;

	RctSetRectangle(&r, 0, 15, 160, 24);
	WinEraseRectangle(&r, 0);
	FntSetFont(stdFont);
	WinDrawTruncChars(gHeadApp, StrLen(gHeadApp), 0, 15, 160);
	FntSetFont(boldFont);
	WinDrawTruncChars(gHeadWho, StrLen(gHeadWho), 0, 26, 160);
	FntSetFont(stdFont);
}

/* (Re)fills the form from the store, scrolled to the newest message. */
static void ShowThreadText(FormType *frm, Boolean draw)
{
	FieldType *fld = GetObject(frm, DetailBody);
	UInt16 pos, textH, fieldH, reply = FrmGetObjectIndex(frm, DetailReply), btn;

	FldSetTextHandle(fld, NULL);
	BuildThread();
	if (!gThreadText) {
		FrmGotoForm(MainForm);
		return;
	}
	FldSetTextHandle(fld, gThreadText);
	FldGetScrollValues(fld, &pos, &textH, &fieldH);
	if (textH > fieldH)
		FldScrollField(fld, textH - fieldH, winDown);
	btn = FrmGetObjectIndex(frm, DetailReplyBtn);
	if (gReplyId) {
		FrmShowObject(frm, reply);
		FrmShowObject(frm, btn);
	} else {
		FrmHideObject(frm, reply);
		FrmHideObject(frm, btn);
	}
	if (draw) {
		FldDrawField(fld);
		DrawThreadHeader();
	}
	UpdateBodyScroll(frm);
}

static void ActionDone(Boolean queued, const Char *sent, const Char *waiting)
{
	Char msg[48];

	if (!queued) {
		FrmCustomAlert(InfoAlert, "Trop d'actions en attente du t\xe9l\xe9phone. Connectez-vous d'abord.", "", "");
		return;
	}
	if (gEng->session.state == PC_SESSION_LIVE)
		StrCopy(msg, sent);
	else
		StrPrintF(msg, "%s (%u en attente)", waiting, gEng->saved.count);
	StrCopy(gNote, msg);
	FrmGotoForm(MainForm);
}

static void Reply(FormType *frm)
{
	Char *text = FldGetTextPtr(GetObject(frm, DetailReply));

	if (!gReplyId || !text || !*text)
		return;
	ActionDone(EngineReply(gEng, gReplyId, text), "R\xe9ponse envoy\xe9\x65", "R\xe9ponse gard\xe9\x65");
}

/* Dismisses, on the phone, every notification of the thread still there. */
static void DismissThread(void)
{
	UInt16 idx[THREAD_MSG_MAX], n, i;
	NotifView v;
	MemHandle h;
	UInt32 id;
	Boolean active, queued = true;

	n = ThreadMembers(gDb, gThreadKey, idx, THREAD_MSG_MAX);
	for (i = 0; i < n && queued; i++) {
		h = StoreLock(gDb, idx[i], &v);
		if (!h)
			continue;
		id = v.hdr->id;
		active = (v.hdr->flags & NF_ACTIVE) != 0;
		MemHandleUnlock(h);
		if (!active)
			continue;
		queued = EngineDismiss(gEng, id);
		if (queued)
			StoreSetFlagAt(gDb, idx[i], NF_ACTIVE, false);
	}
	ActionDone(queued, "Effac\xe9 sur le t\xe9l\xe9phone", "Effacement gard\xe9");
}

static void ShowThread(UInt32 key)
{
	gThreadKey = key;
	FrmGotoForm(DetailForm);
}

/* The thread of notification id (popup "Voir"). */
static void ShowThreadOf(UInt32 id)
{
	UInt16 index = StoreFind(gDb, id);
	NotifView v;
	MemHandle h = index == STORE_NONE ? NULL : StoreLock(gDb, index, &v);

	if (!h)
		return;
	gThreadKey = ThreadKey(&v);
	MemHandleUnlock(h);
	FrmGotoForm(DetailForm);
}

static Boolean ReplyEmpty(FormType *frm)
{
	Char *text = FldGetTextPtr(GetObject(frm, DetailReply));

	return !text || !*text;
}

static Boolean DetailHandleEvent(EventType *e)
{
	FormType *frm = FrmGetActiveForm();

	switch (e->eType) {
	case frmOpenEvent:
		ShowThreadText(frm, false);
		FrmDrawForm(frm);
		DrawThreadHeader();
		if (gReplyId)
			FrmSetFocus(frm, FrmGetObjectIndex(frm, DetailReply));
		return true;
	case frmUpdateEvent:
		FrmDrawForm(frm);
		DrawThreadHeader();
		return true;
	case frmCloseEvent:
		FldSetTextHandle(GetObject(frm, DetailBody), NULL); /* the text is ours, not the field's */
		if (gThreadText)
			MemHandleFree(gThreadText);
		gThreadText = NULL;
		return false;
	case sclRepeatEvent:
		ScrollBody(frm, e->data.sclRepeat.newValue - e->data.sclRepeat.value);
		return false;
	case keyDownEvent:
		/* up/down scroll the messages; left goes back unless a reply is being typed (it moves the cursor
		 * then); center sends the reply */
		if (NavDirectionPressed(e, Up)) {
			ScrollBody(frm, -3);
			return true;
		}
		if (NavDirectionPressed(e, Down)) {
			ScrollBody(frm, 3);
			return true;
		}
		if (NavDirectionPressed(e, Left) && ReplyEmpty(frm)) {
			FrmGotoForm(MainForm);
			return true;
		}
		if (NavSelectPressed(e)) {
			if (!ReplyEmpty(frm))
				Reply(frm);
			return true;
		}
		break;
	case ctlSelectEvent:
		switch (e->data.ctlSelect.controlID) {
		case DetailReplyBtn:
			Reply(frm);
			return true;
		case DetailDismissBtn:
			DismissThread();
			return true;
		case DetailBackBtn:
			FrmGotoForm(MainForm);
			return true;
		}
		break;
	default:
		break;
	}
	return false;
}

/* ---- main form events ---- */

static void OpenSelected(FormType *frm)
{
	Int16 sel = LstGetSelection(GetObject(frm, MainList));

	if (sel != noListSelection && sel < (Int16)gThreadCount)
		ShowThread(gThreads[sel].key);
}

static Boolean MainHandleEvent(EventType *e)
{
	FormType *frm = FrmGetActiveForm();
	ListType *lst;

	switch (e->eType) {
	case frmOpenEvent:
		LstSetDrawFunction(GetObject(frm, MainList), DrawRow);
		RefreshList(false);
		FrmDrawForm(frm);
		DrawStatus();
		return true;
	case frmUpdateEvent:
		FrmDrawForm(frm);
		DrawStatus();
		return true;
	case lstSelectEvent:
		OpenSelected(frm);
		return true;
	case sclRepeatEvent:
		lst = GetObject(frm, MainList);
		LstSetTopItem(lst, e->data.sclRepeat.newValue);
		LstDrawList(lst);
		return false;
	case keyDownEvent:
		if (NavSelectPressed(e)) {
			OpenSelected(frm);
			return true;
		}
		if (NavDirectionPressed(e, Up) || NavDirectionPressed(e, Down)) {
			MoveSelection(frm, NavDirectionPressed(e, Up) ? -1 : 1);
			return true;
		}
		break;
	case menuEvent:
		switch (e->data.menu.itemID) {
		case MenuConnect:
			if (!gEng->running)
				Connect();
			return true;
		case MenuDisconnect:
			Disconnect();
			return true;
		case MenuPhone:
			if (gEng->running)
				Disconnect();
			if (PickPhone())
				Connect();
			FrmUpdateForm(MainForm, frmRedrawUpdateCode);
			return true;
		case MenuClear:
			if (FrmAlert(ClearAlert) == 1) {
				StoreClear(gDb);
				RefreshList(true);
			}
			return true;
		}
		break;
	default:
		break;
	}
	return false;
}

static Boolean AppHandleEvent(EventType *e)
{
	FormType *frm;

	if (e->eType != frmLoadEvent)
		return false;
	frm = FrmInitForm(e->data.frmLoad.formID);
	FrmSetActiveForm(frm);
	if (e->data.frmLoad.formID == MainForm)
		FrmSetEventHandler(frm, MainHandleEvent);
	else if (e->data.frmLoad.formID == DetailForm)
		FrmSetEventHandler(frm, DetailHandleEvent);
	return true;
}

static void AppEventLoop(void)
{
	EventType e;
	UInt16 err;
	Boolean more;

	do {
		/* The engine's callbacks run inside EvtGetEvent/SysHandleEvent and wake it (EvtWakeup) when something
		 * changed: no polling, except for the emulator's stand-in link. */
		more = LinkPoll(&gEng->link);
		EvtGetEvent(&e, more || gAutoConnect ? 1 : evtWaitForever);
		if ((e.eType == penDownEvent || e.eType == keyDownEvent) && gNote[0]) {
			gNote[0] = 0;
			DrawStatus();
		}
		if (!SysHandleEvent(&e) && !MenuHandleEvent(NULL, &e, &err) && !AppHandleEvent(&e))
			FrmDispatchEvent(&e);
		if (gAutoConnect && FrmGetActiveFormID() == MainForm && e.eType == nilEvent) {
			gAutoConnect = false;
			Connect();
		}
		if (gEng->ledOn && EngineDisplayOn(gEng))
			EngineSeen(gEng); /* screen back on with Palm Companion in front */
		if (gEng->changes != gSeenChanges) {
			gSeenChanges = gEng->changes;
			if (FrmGetActiveFormID() == MainForm) {
				RefreshList(true);
				DrawStatus();
			} else if (FrmGetActiveFormID() == DetailForm) {
				ShowThreadText(FrmGetActiveForm(), true);
			}
		}
	} while (e.eType != appStopEvent);
}

UInt32 PilotMain(UInt16 cmd, MemPtr cmdPBP, UInt16 launchFlags)
{
	(void)cmdPBP;
	(void)launchFlags;
	if (cmd == sysAppLaunchCmdSystemReset) {
		EngineReset(); /* no globals here */
		return 0;
	}
	if (cmd != sysAppLaunchCmdNormalLaunch)
		return 0;
	gDb = StoreOpen();
	gEng = gDb ? EngineLoad() : NULL;
	if (!gEng) {
		FrmCustomAlert(InfoAlert, "Impossible d'ouvrir l'historique.", "", "");
		if (gDb)
			DmCloseDatabase(gDb);
		return 0;
	}
	gEng->uiDb = gDb;
	gSeenChanges = gEng->changes;
	EngineSeen(gEng);
	gAutoConnect = !gEng->running && gEng->config.hasPhone && gEng->config.wantLink;
	FrmGotoForm(MainForm);
	if (gEng->openId) { /* the popup's "Voir" */
		ShowThreadOf(gEng->openId);
		gEng->openId = 0;
	}
	AppEventLoop();
	FrmCloseAllForms();
	gEng->uiDb = NULL;
	EngineFree(gEng); /* only if offline: a running engine stays */
	DmCloseDatabase(gDb);
	return 0;
}
