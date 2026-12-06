/* Palm Companion: the phone's notifications on the Palm, with quick replies.
 * The work happens in the background engine (engine.h), which outlives the app; this is its UI.
 * Main form: status line and notification history. Detail form: one notification, reply, dismiss. */
#include <PalmOS.h>

#include "app.h"
#include "engine.h"
#include "resource.h"

#define unixToPalm 2082844800UL /* seconds from 1904-01-01 to 1970-01-01 */

static Engine *gEng;            /* running (system-owned) or offline (ours) */
static DmOpenRef gDb;           /* the history, open while the app runs; the engine writes through it */
static UInt32 gSeenChanges;     /* gEng->changes last drawn */
static Char gNote[48];          /* replaces the status line until the next tap or key */
static UInt32 gDetailId;        /* notification shown by DetailForm */
static MemHandle gDetailRec;    /* its record, copied */
static Boolean gAutoConnect;    /* restart the engine once the main form is on screen */

static void *GetObject(FormType *frm, UInt16 id)
{
	return FrmGetObjectPtr(frm, FrmGetObjectIndex(frm, id));
}

/* ---- main form ---- */

static void StatusText(Char *s)
{
	if (gNote[0]) {
		StrCopy(s, gNote);
		return;
	}
	if (!gEng->config.hasPhone)
		StrCopy(s, "Aucun t\xe9l\xe9phone choisi");
	else if (!gEng->running)
		StrCopy(s, "D\xe9\x63onnect\xe9");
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

/* One history row: bullet if unread and still on the phone, who, what, when. */
static void DrawRow(Int16 item, RectangleType *b, Char **unused)
{
	NotifView v;
	MemHandle h = StoreLock(gDb, (UInt16)item, &v);
	Char when[longDateStrLength + 1], who[80];
	Coord x = b->topLeft.x, w = b->extent.x, ww;
	Boolean fresh;

	(void)unused;
	if (!h)
		return;
	fresh = (v.hdr->flags & NF_ACTIVE) && !(v.hdr->flags & NF_READ);
	FormatWhen(v.hdr->posted, when);
	FntSetFont(stdFont);
	ww = FntCharsWidth(when, StrLen(when));
	WinDrawChars(when, StrLen(when), x + w - ww, b->topLeft.y);
	w -= ww + 3;
	if (fresh)
		WinDrawChars("\x95", 1, x, b->topLeft.y);
	else if (v.hdr->flags & NF_ACTIVE)
		WinDrawChars("-", 1, x + 1, b->topLeft.y);
	x += 7;
	w -= 7;
	who[0] = 0;
	if (*v.conversation && StrCompare(v.conversation, v.sender) != 0) {
		Cat(who, v.conversation, 30);
		Cat(who, "/", 1);
		Cat(who, v.sender, 30);
	} else {
		Cat(who, *v.sender ? v.sender : v.app, 60);
	}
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

static void RefreshList(Boolean draw)
{
	FormType *frm = FrmGetActiveForm();
	ListType *lst;

	if (FrmGetActiveFormID() != MainForm)
		return;
	lst = GetObject(frm, MainList);
	LstSetListChoices(lst, NULL, (Int16)StoreCount(gDb));
	LstSetSelection(lst, noListSelection);
	if (draw)
		LstDrawList(lst);
}

static void ShowConnectLabel(void)
{
	FormType *frm = FrmGetActiveForm();

	if (FrmGetActiveFormID() == MainForm)
		CtlSetLabel(GetObject(frm, MainConnectBtn), gEng->running ? "D\xe9\x63onnecter" : "Connecter");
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
	ShowConnectLabel();
	DrawStatus();
}

static void Disconnect(void)
{
	EngineStop(gEng);
	ShowConnectLabel();
	DrawStatus();
}

/* ---- detail form ---- */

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

static void DrawDetailHeader(void)
{
	NotifView v;
	Char line[100], when[longDateStrLength + timeStringLength + 2];
	DateTimeType dt;

	if (!gDetailRec)
		return;
	StoreView(MemHandleLock(gDetailRec), &v);
	TimSecondsToDateTime(v.hdr->posted + unixToPalm + gEng->config.tzOffsetMin * 60, &dt);
	DateToAscii((UInt8)dt.month, (UInt8)dt.day, (UInt16)dt.year, (DateFormatType)PrefGetPreference(prefDateFormat), when);
	StrCat(when, " ");
	TimeToAscii((UInt8)dt.hour, (UInt8)dt.minute, (TimeFormatType)PrefGetPreference(prefTimeFormat),
	            when + StrLen(when));
	FntSetFont(stdFont);
	line[0] = 0;
	Cat(line, v.app, 40);
	Cat(line, "  ", 2);
	Cat(line, when, sizeof(when));
	if (!(v.hdr->flags & NF_ACTIVE))
		Cat(line, " (trait\xe9)", 10);
	WinDrawTruncChars(line, StrLen(line), 0, 15, 160);
	FntSetFont(boldFont);
	line[0] = 0;
	if (*v.conversation && StrCompare(v.conversation, v.sender) != 0) {
		Cat(line, v.conversation, 45);
		Cat(line, " / ", 3);
	}
	Cat(line, v.sender, 45);
	WinDrawTruncChars(line, StrLen(line), 0, 26, 160);
	FntSetFont(stdFont);
	MemHandleUnlock(gDetailRec);
}

static void OpenDetail(FormType *frm)
{
	NotifView v;
	Char *base;
	UInt16 index = StoreFind(gDb, gDetailId), off, len;
	Boolean canReply;

	gDetailRec = index == STORE_NONE ? NULL : StoreCopy(gDb, index);
	if (!gDetailRec) {
		FrmGotoForm(MainForm);
		return;
	}
	base = MemHandleLock(gDetailRec);
	StoreView(base, &v);
	off = (UInt16)(v.body - base);
	len = StrLen(v.body);
	canReply = (v.hdr->flags & NF_REPLY) != 0;
	MemHandleUnlock(gDetailRec);
	FldSetText(GetObject(frm, DetailBody), gDetailRec, off, len + 1);
	if (!canReply) {
		FrmHideObject(frm, FrmGetObjectIndex(frm, DetailReply));
		FrmHideObject(frm, FrmGetObjectIndex(frm, DetailReplyBtn));
	}
	FrmDrawForm(frm);
	DrawDetailHeader();
	UpdateBodyScroll(frm);
	if (canReply)
		FrmSetFocus(frm, FrmGetObjectIndex(frm, DetailReply));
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

static void ShowDetail(UInt32 id)
{
	gDetailId = id;
	StoreSetFlag(gDb, id, NF_READ, true);
	FrmGotoForm(DetailForm);
}

static Boolean DetailHandleEvent(EventType *e)
{
	FormType *frm = FrmGetActiveForm();
	FieldType *fld;
	Char *text;

	switch (e->eType) {
	case frmOpenEvent:
		OpenDetail(frm);
		return true;
	case frmUpdateEvent:
		FrmDrawForm(frm);
		DrawDetailHeader();
		return true;
	case frmCloseEvent:
		/* the record copy is ours, not the field's */
		FldSetTextHandle(GetObject(frm, DetailBody), NULL);
		if (gDetailRec)
			MemHandleFree(gDetailRec);
		gDetailRec = NULL;
		return false;
	case sclRepeatEvent:
		ScrollBody(frm, e->data.sclRepeat.newValue - e->data.sclRepeat.value);
		return false;
	case keyDownEvent:
		if (e->data.keyDown.chr == vchrPageUp || e->data.keyDown.chr == vchrPageDown) {
			ScrollBody(frm, e->data.keyDown.chr == vchrPageUp ? -5 : 5);
			return true;
		}
		break;
	case ctlSelectEvent:
		switch (e->data.ctlSelect.controlID) {
		case DetailReplyBtn:
			fld = GetObject(frm, DetailReply);
			text = FldGetTextPtr(fld);
			if (!text || !*text)
				return true;
			StoreSetFlag(gDb, gDetailId, NF_READ, true);
			ActionDone(EngineReply(gEng, gDetailId, text), "R\xe9ponse envoy\xe9\x65", "R\xe9ponse gard\xe9\x65");
			return true;
		case DetailDismissBtn:
			StoreSetFlag(gDb, gDetailId, NF_ACTIVE, false);
			ActionDone(EngineDismiss(gEng, gDetailId), "Effac\xe9\x65 sur le t\xe9l\xe9phone", "Effacement gard\xe9");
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

static Boolean MainHandleEvent(EventType *e)
{
	FormType *frm = FrmGetActiveForm();
	MemHandle h;
	NotifView v;
	UInt32 id;

	switch (e->eType) {
	case frmOpenEvent:
		LstSetDrawFunction(GetObject(frm, MainList), DrawRow);
		RefreshList(false);
		ShowConnectLabel();
		FrmDrawForm(frm);
		DrawStatus();
		return true;
	case frmUpdateEvent:
		FrmDrawForm(frm);
		DrawStatus();
		return true;
	case lstSelectEvent:
		h = StoreLock(gDb, (UInt16)e->data.lstSelect.selection, &v);
		if (!h)
			return true;
		id = v.hdr->id;
		MemHandleUnlock(h);
		ShowDetail(id);
		return true;
	case ctlSelectEvent:
		switch (e->data.ctlSelect.controlID) {
		case MainConnectBtn:
			if (gEng->running)
				Disconnect();
			else
				Connect();
			return true;
		case MainPhoneBtn:
			if (gEng->running)
				Disconnect();
			if (PickPhone())
				Connect();
			FrmUpdateForm(MainForm, frmRedrawUpdateCode);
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
			RefreshList(true);
			DrawStatus();
			ShowConnectLabel();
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
	if (gEng->openId) { /* the popup's "Voir" */
		FrmGotoForm(MainForm);
		ShowDetail(gEng->openId);
		gEng->openId = 0;
	} else {
		FrmGotoForm(MainForm);
	}
	AppEventLoop();
	FrmCloseAllForms();
	gEng->uiDb = NULL;
	EngineFree(gEng); /* only if offline: a running engine stays */
	DmCloseDatabase(gDb);
	return 0;
}
