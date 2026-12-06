/* Palm Companion: the phone's notifications on the Palm, with quick replies.
 * The work happens in the background engine (engine.h), which outlives the app; this is its UI.
 * Main form: status line and the conversation threads. Detail form: one conversation, drawn by the app, and a
 * reply field that grows with its text.
 * 5-way: PalmOne's macros cover both the Treo (rocker chars) and palmOne (vchrNavChange) navigators, and fall
 * back to page up/down (palmOneNavigator.h:242-330); arrow chars are taken too (a focused field may get them). */
#include <PalmOS.h>
#include <palmOneNavigator.h>

#include "app.h"
#include "engine.h"
#include "resource.h"
#include "thread.h"

#define unixToPalm 2082844800UL /* seconds from 1904-01-01 to 1970-01-01 */

/* ---- UI preferences (prefUi), loaded at launch, saved at exit ---- */

#define DRAFT_MAX 8 /* CBA: unsent replies kept, oldest dropped first */

typedef struct {
	UInt32 key;                 /* ThreadKey, 0 = free */
	Char text[PC_REPLY_MAX + 1];
	UInt8 pad;
} Draft;

typedef struct {
	UInt8 navTabs;              /* left/right in the list: 0 = open/back (right opens), 1 = switch app tabs */
	UInt8 pad;
	Char tab[32];               /* app shown by the list, "" = all */
	Draft drafts[DRAFT_MAX];    /* packed at the front, oldest first */
} UiPrefs;

static UiPrefs gUi;

static Engine *gEng;            /* running (system-owned) or offline (ours) */
static DmOpenRef gDb;           /* the history, open while the app runs; the engine writes through it */
static UInt32 gSeenChanges;     /* gEng->changes last drawn */
static Char gNote[48];          /* replaces the status line until the next tap or key */
static Boolean gAutoConnect;    /* restart the engine once the main form is on screen */
static Thread gThreads[THREAD_MAX]; /* of the current tab */
static UInt16 gThreadCount;
static AppTab gTabs[TAB_MAX];
static UInt16 gTabCount;
static UInt16 gOtherUnread;     /* unread outside the current tab */
static Coord gTriggerX;         /* left end of the tab trigger in the title row */
static Boolean gStatusHidden;   /* main form: no status line, the list starts under the title */

/* ---- conversation layout: one header line per message ("who<TAB>when"), then its wrapped body ---- */

#define LINES_MAX 600 /* CBA: wrapped lines kept; THREAD_MSG_MAX messages rarely reach it, the rest is cut */
#define lineH 11      /* stdFont and boldFont line height */
#define headGap 3     /* space above each message but the first */
#define mineIndent 20 /* the user's own messages: right-aligned, narrower */
#define replyBottom 144 /* the reply field grows upwards from here */
#define replyMaxH 44    /* 4 lines */

enum { LINE_HEAD = 0, LINE_BODY };

typedef struct {
	UInt16 off, len;   /* into gThreadText */
	UInt8 kind, mine;
} MsgLine;

static UInt32 gThreadKey;       /* thread shown by DetailForm */
static UInt32 gOpenKey;         /* thread DetailForm was opened on: its draft is saved under it at close */
static Boolean gNewBelow;       /* new messages arrived under the scrolled-up view */
static UInt16 gBtnSel;          /* the button the 5-way selected (DetailReplyBtn, DetailBackBtn), 0 if none */
static MemHandle gThreadText;   /* per message: "who<TAB>when", NUL, body, NUL */
static MsgLine gLines[LINES_MAX];
static UInt16 gLineCount, gTop;
static UInt32 gReplyId;         /* newest notification of the thread that takes a reply, 0 if none */
static Char gReplyApp[32], gReplyConv[64], gReplySender[64]; /* where a reply's local copy goes */
static UInt32 gReplyThread;
static Char gHeadName[64], gHeadApp[32];

static void *GetObject(FormType *frm, UInt16 id)
{
	return FrmGetObjectPtr(frm, FrmGetObjectIndex(frm, id));
}

static void Copy(Char *dst, const Char *src, UInt16 size)
{
	StrNCopy(dst, src, size - 1);
	dst[size - 1] = 0;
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

static UInt32 NowUnix(void)
{
	return TimGetSeconds() - unixToPalm - gEng->config.tzOffsetMin * 60;
}

/* Who a thread is with: the conversation, else the sender, else the app. */
static const Char *ThreadName(const NotifView *v)
{
	return *v->conversation ? v->conversation : *v->sender ? v->sender : v->app;
}

/* Text at the right end of the title row, past the title tab (the tab trigger, the app name, notes), with a
 * small down triangle after it if arrow. Returns where the text starts. */
static Coord DrawTitleRight(const Char *s, Boolean arrow)
{
	RectangleType r;
	FormType *frm = FrmGetActiveForm();
	const Char *title = FrmGetTitle(frm);
	Coord tab, w, right = arrow ? 152 : 159, i;

	FntSetFont(boldFont);
	tab = (title ? FntCharsWidth(title, StrLen(title)) : 0) + 12;
	FntSetFont(stdFont);
	w = FntCharsWidth(s, StrLen(s));
	if (w > right - tab)
		w = right - tab;
	RctSetRectangle(&r, tab, 0, 160 - tab, 13);
	WinEraseRectangle(&r, 0);
	WinDrawTruncChars(s, StrLen(s), right - w, 1, w);
	for (i = 0; arrow && i < 3; i++)
		WinDrawLine(154 + i, 5 + i, 158 - i, 5 + i);
	return right - w;
}

/* ---- 5-way ----
 * Measured on the Treo 650 (2026-12-06): up/down come as vchrPageUp/vchrPageDown (0x0B/0x0C) with
 * commandKeyMask and keyCode 0x0B/0x0C. PalmOne's NavDirectionPressed misses them: that keyCode has bits it takes
 * for palmOne nav bits, so it classifies the event as a palmOne one and then finds no direction (the trap
 * palmOneNavigator.h:106-117 describes for the Treo 600). So the chars are tested first. Left/right come as
 * vchrRockerLeft/Right (0x134/0x135), commandKeyMask. */

static Boolean KeyUp(EventType *e)
{
	WChar c = e->data.keyDown.chr;

	return c == vchrPageUp || c == chrUpArrow || NavDirectionPressed(e, Up);
}

static Boolean KeyDown(EventType *e)
{
	WChar c = e->data.keyDown.chr;

	return c == vchrPageDown || c == chrDownArrow || NavDirectionPressed(e, Down);
}

static Boolean KeyLeft(EventType *e)
{
	WChar c = e->data.keyDown.chr;

	return c == vchrRockerLeft || c == chrLeftArrow || NavDirectionPressed(e, Left);
}

static Boolean KeyRight(EventType *e)
{
	WChar c = e->data.keyDown.chr;

	return c == vchrRockerRight || c == chrRightArrow || NavDirectionPressed(e, Right);
}

static Boolean KeyCenter(EventType *e)
{
	return e->data.keyDown.chr == vchrRockerCenter || NavSelectPressed(e);
}

/* ---- main form ---- */

static void StatusText(Char *s)
{
	const Char *name = gEng->config.phoneName[0] ? gEng->config.phoneName : TR("phone", "t\xe9l\xe9phone");

	if (gNote[0]) {
		StrCopy(s, gNote);
		return;
	}
	if (!gEng->config.hasPhone)
		StrCopy(s, TR("No phone chosen", "Aucun t\xe9l\xe9phone choisi"));
	else if (!gEng->running)
		StrCopy(s, TR("Disconnected (Options > Connect)", "D\xe9\x63onnect\xe9 (Options > Connecter)"));
	else if (gEng->link.state == LINK_CONNECTING)
		StrPrintF(s, TR("Connecting to %s...", "Connexion \xe0 %s..."), name);
	else if (gEng->link.state == LINK_OPEN && gEng->session.state == PC_SESSION_LIVE)
		StrPrintF(s, TR("Connected to %s", "Connect\xe9 \xe0 %s"), name);
	else if (gEng->link.state == LINK_OPEN)
		StrPrintF(s, TR("Syncing with %s...", "Synchronisation avec %s..."), name);
	else
		StrPrintF(s, TR("%s unreachable (%x)", "%s injoignable (%x)"), name, gEng->link.lastErr);
	if (gEng->saved.count)
		StrPrintF(s + StrLen(s), TR(", %u to send", ", %u \xe0 envoyer"), gEng->saved.count);
}

/* Nothing to say: connected, live, nothing waiting, no note. The list then takes the status line's room. */
static Boolean StatusHidden(void)
{
	return !gNote[0] && gEng->running && gEng->link.state == LINK_OPEN &&
	       gEng->session.state == PC_SESSION_LIVE && !gEng->saved.count;
}

/* Places the list and its scroll bar under the status line, or under the title when it is hidden. Returns true if
 * that moved them. */
static Boolean LayoutMain(FormType *frm, Boolean force)
{
	Boolean hide = StatusHidden();
	RectangleType r;
	Int16 rows = hide ? 13 : 12;

	if (hide == gStatusHidden && !force)
		return false;
	gStatusHidden = hide;
	/* the phone's name moves to the title while the status line is away */
	FrmSetTitle(frm, hide && gEng->config.phoneName[0] ? gEng->config.phoneName : "Palm Companion");
	RctSetRectangle(&r, 0, hide ? 15 : 28, 152, rows * lineH);
	FrmSetObjectBounds(frm, FrmGetObjectIndex(frm, MainList), &r);
	LstSetHeight(GetObject(frm, MainList), rows);
	r.topLeft.x = 153;
	r.extent.x = 7;
	FrmSetObjectBounds(frm, FrmGetObjectIndex(frm, MainScroll), &r);
	return true;
}

static void UpdateListScroll(FormType *frm)
{
	ListType *lst = GetObject(frm, MainList);
	Int16 vis = LstGetVisibleItems(lst), max = (Int16)gThreadCount > vis ? (Int16)gThreadCount - vis : 0;

	SclSetScrollBar(GetObject(frm, MainScroll), LstGetTopItem(lst), 0, max, vis > 1 ? vis - 1 : 1);
}

/* Title row: the tab trigger, "Tous (3)" or "WhatsApp (1) +2" (unread elsewhere). Status line under it, unless
 * hidden (the list moves when that flips). */
static void DrawStatus(void)
{
	FormType *frm = FrmGetActiveForm();
	RectangleType r;
	Char s[80];
	UInt16 i, unread = 0;

	if (FrmGetActiveFormID() != MainForm)
		return;
	if (LayoutMain(frm, false)) {
		RctSetRectangle(&r, 0, 15, 160, 145);
		WinEraseRectangle(&r, 0);
		LstDrawList(GetObject(frm, MainList));
		UpdateListScroll(frm);
		SclDrawScrollBar(GetObject(frm, MainScroll));
	}
	if (!gStatusHidden) {
		StatusText(s);
		RctSetRectangle(&r, 0, 15, 160, 12);
		WinEraseRectangle(&r, 0);
		FntSetFont(stdFont);
		WinDrawTruncChars(s, StrLen(s), 2, 15, 156);
	}
	for (i = 0; i < gThreadCount; i++)
		unread += gThreads[i].unread;
	StrCopy(s, gUi.tab[0] ? gUi.tab : TR("All", "Tous"));
	if (unread)
		StrPrintF(s + StrLen(s), " (%u)", unread);
	if (gOtherUnread)
		StrPrintF(s + StrLen(s), " +%u", gOtherUnread);
	gTriggerX = DrawTitleRight(s, true);
}

static void Note(const Char *s)
{
	Copy(gNote, s, sizeof(gNote));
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
	Cat(who, (v.hdr->flags & NF_MINE) ? TR(": Me: ", ": Moi: ") : ": ", 7);
	FntSetFont(fresh ? boldFont : stdFont);
	ww = FntCharsWidth(who, StrLen(who));
	if (ww > w * 2 / 3)
		ww = w * 2 / 3;
	WinDrawTruncChars(who, StrLen(who), x, b->topLeft.y, ww);
	FntSetFont(stdFont);
	WinDrawTruncChars(v.body, LineLen(v.body), x + ww, b->topLeft.y, w - ww);
	MemHandleUnlock(h);
}

static Int16 CurrentTab(void);

/* Rebuilds the threads of the current tab and the tabs' unread counts. */
static void BuildThreads(void)
{
	UInt16 i;

	gTabCount = ThreadApps(gDb, gTabs, TAB_MAX); /* CBA: a second scan of the history */
	if (!CurrentTab())
		gUi.tab[0] = 0; /* its app left the history (or the tabs) */
	gThreadCount = ThreadsBuild(gDb, gUi.tab, gThreads, THREAD_MAX);
	gOtherUnread = 0;
	for (i = 0; gUi.tab[0] && i < gTabCount; i++)
		if (StrCompare(gTabs[i].app, gUi.tab) != 0)
			gOtherUnread += gTabs[i].unread;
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
	BuildThreads();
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

/* ---- app tabs: "Tous" then the apps in the history, most recent first ---- */

static Char gTabLabels[TAB_MAX + 1][40];
static Char *gTabChoices[TAB_MAX + 1];

/* Index of the current tab: 0 = Tous, i + 1 = gTabs[i]. An app gone from the history counts as Tous. */
static Int16 CurrentTab(void)
{
	UInt16 i;

	for (i = 0; gUi.tab[0] && i < gTabCount; i++)
		if (StrCompare(gTabs[i].app, gUi.tab) == 0)
			return (Int16)i + 1;
	return 0;
}

static void SetTab(FormType *frm, Int16 tab)
{
	ListType *lst = GetObject(frm, MainList);

	if (tab > 0)
		Copy(gUi.tab, gTabs[tab - 1].app, sizeof(gUi.tab));
	else
		gUi.tab[0] = 0;
	RefreshList(false);
	if (LstGetSelection(lst) == noListSelection && gThreadCount)
		LstSetSelection(lst, 0);
	LstSetTopItem(lst, 0);
	if (LstGetSelection(lst) != noListSelection)
		LstMakeItemVisible(lst, LstGetSelection(lst));
	LstDrawList(lst);
	UpdateListScroll(frm);
	DrawStatus();
}

/* navTabs: left/right go to the previous/next tab, wrapping. */
static void CycleTab(FormType *frm, Int16 delta)
{
	Int16 n = (Int16)gTabCount + 1;

	SetTab(frm, (CurrentTab() + delta + n) % n);
}

/* The tab list, popped up from the title row's trigger. */
static void PickTab(FormType *frm)
{
	ListType *lst = GetObject(frm, MainTabList);
	RectangleType r;
	UInt16 i, total = 0, n = gTabCount + 1;
	Coord w, maxW = 0;
	Int16 sel;

	for (i = 0; i < gTabCount; i++)
		total += gTabs[i].unread;
	FntSetFont(stdFont);
	for (i = 0; i < n; i++) {
		StrCopy(gTabLabels[i], i ? "" : TR("All", "Tous"));
		if (i)
			Cat(gTabLabels[i], gTabs[i - 1].app, 28);
		if (i ? gTabs[i - 1].unread : total)
			StrPrintF(gTabLabels[i] + StrLen(gTabLabels[i]), " (%u)", i ? gTabs[i - 1].unread : total);
		gTabChoices[i] = gTabLabels[i];
		w = FntCharsWidth(gTabLabels[i], StrLen(gTabLabels[i]));
		if (w > maxW)
			maxW = w;
	}
	maxW += 8;
	if (maxW > 158)
		maxW = 158;
	RctSetRectangle(&r, 159 - maxW, 1, maxW, lineH);
	FrmSetObjectBounds(frm, FrmGetObjectIndex(frm, MainTabList), &r);
	LstSetListChoices(lst, gTabChoices, (Int16)n);
	LstSetHeight(lst, n > 13 ? 13 : (Int16)n);
	LstSetSelection(lst, CurrentTab());
	LstMakeItemVisible(lst, CurrentTab());
	sel = LstPopupList(lst);
	if (sel != noListSelection)
		SetTab(frm, sel);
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
		gPeerNames[n] = TR("Other device...", "Autre appareil...");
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
	if (sel >= 0 && sel < (Int16)n) {
		addr = gPeers[sel].addr;
		Copy(gEng->config.phoneName, gPeers[sel].name, sizeof(gEng->config.phoneName));
	} else if (LinkDiscover(&addr) != errNone) {
		return false;
	} else {
		gEng->config.phoneName[0] = 0; /* the phone's HELLO gives it */
	}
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
		StrPrintF(msg, TR("Could not start (%x)", "D\xe9marrage impossible (%x)"), err);
		Note(msg);
	}
	DrawStatus();
}

static void Disconnect(void)
{
	EngineStop(gEng);
	DrawStatus();
}

/* ---- detail form: one conversation ---- */

static void AddLine(UInt16 off, UInt16 len, UInt8 kind, Boolean mine)
{
	if (gLineCount == LINES_MAX)
		return;
	gLines[gLineCount].off = off;
	gLines[gLineCount].len = len;
	gLines[gLineCount].kind = kind;
	gLines[gLineCount].mine = mine;
	gLineCount++;
}

static void MsgBounds(FormType *frm, RectangleType *r)
{
	FrmGetObjectBounds(frm, FrmGetObjectIndex(frm, DetailMsgs), r);
}

/* Height of line i when it is not the first one shown (a header gets a gap above it). */
static Coord LineHeight(UInt16 i)
{
	return gLines[i].kind == LINE_HEAD && i ? lineH + headGap : lineH;
}

/* The first line that still shows the last line at the bottom. */
static UInt16 MaxTop(FormType *frm)
{
	RectangleType r;
	Coord h;
	UInt16 top = gLineCount;

	MsgBounds(frm, &r);
	for (h = 0; top > 0 && h + lineH <= r.extent.y; top--)
		h += top - 1 == 0 ? lineH : LineHeight(top - 1);
	return top < gLineCount && h > r.extent.y ? top + 1 : top;
}

static UInt16 VisibleLines(FormType *frm)
{
	RectangleType r;

	MsgBounds(frm, &r);
	return (UInt16)(r.extent.y / lineH);
}

/* The thread's messages, oldest first, laid out in lines for the gadget width. Marks them read and finds the
 * notification a reply goes to. */
static void BuildThread(FormType *frm)
{
	UInt16 idx[THREAD_MSG_MAX], n, i, k, len, off = 0, w;
	UInt32 size = 1;
	NotifView v;
	MemHandle h;
	RectangleType r;
	Char *p, *s, when[longDateStrLength + 1];
	Boolean mine, replyActive;

	MsgBounds(frm, &r);
	n = ThreadMembers(gDb, gThreadKey, idx, THREAD_MSG_MAX);
	gReplyId = 0;
	replyActive = false;
	gLineCount = 0;
	for (i = 0; i < n; i++) {
		h = StoreLock(gDb, idx[i], &v);
		if (!h)
			continue;
		if (i == 0) {
			Copy(gHeadName, ThreadName(&v), 31); /* the title placeholder's length (FrmCopyTitle) */
			Copy(gHeadApp, v.app, sizeof(gHeadApp));
		}
		/* the reply goes to the newest message that took one, still on the phone if any: once gone, the phone
		 * replies with the action it kept (NotifListener.replyActions). CBA: if it kept none, the reply is lost
		 * silently (ACKed all the same) */
		if ((v.hdr->flags & NF_REPLY) && !(v.hdr->flags & NF_MINE) && v.hdr->id &&
		    (!gReplyId || (!replyActive && (v.hdr->flags & NF_ACTIVE)))) {
			replyActive = (v.hdr->flags & NF_ACTIVE) != 0;
			gReplyId = v.hdr->id;
			gReplyThread = v.hdr->thread;
			Copy(gReplyApp, v.app, sizeof(gReplyApp));
			Copy(gReplyConv, v.conversation, sizeof(gReplyConv));
			Copy(gReplySender, v.sender, sizeof(gReplySender));
		}
		size += StrLen(v.sender) + StrLen(v.app) + longDateStrLength + 3 + StrLen(v.body) + 1;
		MemHandleUnlock(h);
	}
	if (gThreadText)
		MemHandleFree(gThreadText);
	gThreadText = size < 0xFFF0 ? MemHandleNew(size) : NULL; /* CBA: past 64 KB of text, nothing is shown */
	if (!gThreadText)
		return;
	p = MemHandleLock(gThreadText);
	FntSetFont(stdFont);
	for (i = n; i-- > 0;) {
		h = StoreLock(gDb, idx[i], &v);
		if (!h)
			continue;
		mine = (v.hdr->flags & NF_MINE) != 0;
		s = p + off;
		StrCopy(s, mine ? TR("Me", "Moi") : *v.sender ? v.sender : v.app);
		StrCat(s, "\t");
		FormatWhen(v.hdr->posted, when);
		StrCat(s, when);
		AddLine(off, StrLen(s), LINE_HEAD, mine);
		off += StrLen(s) + 1;
		s = p + off;
		StrCopy(s, v.body);
		w = (UInt16)(mine ? r.extent.x - mineIndent : r.extent.x);
		for (k = 0; s[k]; k += len) {
			len = FntWordWrap(s + k, w);
			if (!len)
				break;
			AddLine(off + k, len, LINE_BODY, mine);
		}
		off += StrLen(s) + 1;
		MemHandleUnlock(h);
		if (!(v.hdr->flags & NF_READ))
			StoreSetFlagAt(gDb, idx[i], NF_READ, true); /* same index: flags do not reorder the store */
	}
	MemHandleUnlock(gThreadText);
}

static void UpdateMsgScroll(FormType *frm)
{
	UInt16 vis = VisibleLines(frm);

	SclSetScrollBar(GetObject(frm, DetailScroll), (Int16)gTop, 0, (Int16)MaxTop(frm), (Int16)(vis > 1 ? vis - 1 : 1));
}

static void DrawMsgs(FormType *frm)
{
	RectangleType r;
	MsgLine *l;
	Char *p, *s, *tab;
	UInt16 i, len, nameLen;
	Coord y, x, right, nameW, timeW;

	MsgBounds(frm, &r);
	WinEraseRectangle(&r, 0);
	right = r.topLeft.x + r.extent.x;
	if (gThreadText) {
		p = MemHandleLock(gThreadText);
		for (i = gTop, y = r.topLeft.y; i < gLineCount; i++) {
			if (i > gTop)
				y += LineHeight(i) - lineH; /* the header gap */
			if (y + lineH > r.topLeft.y + r.extent.y)
				break;
			l = &gLines[i];
			s = p + l->off;
			len = l->len;
			if (l->kind == LINE_HEAD) {
				tab = StrChr(s, '\t');
				nameLen = (UInt16)(tab - s);
				FntSetFont(stdFont);
				timeW = FntCharsWidth(tab + 1, StrLen(tab + 1));
				FntSetFont(boldFont);
				nameW = FntCharsWidth(s, nameLen);
				if (l->mine) { /* "Moi 13:30" at the right */
					x = right - timeW - 4 - nameW;
					WinDrawChars(s, nameLen, x, y);
					FntSetFont(stdFont);
					WinDrawChars(tab + 1, StrLen(tab + 1), right - timeW, y);
				} else {
					WinDrawTruncChars(s, nameLen, r.topLeft.x, y, r.extent.x - timeW - 4);
					FntSetFont(stdFont);
					WinDrawChars(tab + 1, StrLen(tab + 1), right - timeW, y);
				}
			} else {
				FntSetFont(stdFont);
				while (len && (s[len - 1] == '\n' || s[len - 1] == '\r'))
					len--;
				x = l->mine ? right - FntCharsWidth(s, len) : r.topLeft.x;
				WinDrawChars(s, len, x, y);
			}
			y += lineH;
		}
		MemHandleUnlock(gThreadText);
	}
	FntSetFont(stdFont);
	UpdateMsgScroll(frm);
}

static Boolean MsgsGadget(struct FormGadgetTypeInCallback *g, UInt16 cmd, void *param)
{
	(void)g;
	(void)param;
	if (cmd != formGadgetDrawCmd)
		return false;
	DrawMsgs(FrmGetActiveForm());
	return true;
}

static void DrawDetailTitle(void)
{
	DrawTitleRight(gNewBelow ? TR("new", "nouveau") : gHeadApp, false);
}

/* Where the reply field would be, why there is none. */
static void DrawNoReply(void)
{
	const Char *s = TR("No quick reply", "Pas de r\xe9ponse rapide");

	if (gReplyId)
		return;
	FntSetFont(stdFont);
	WinDrawTruncChars(s, StrLen(s), 2, replyBottom - lineH, 156);
}

/* The view reached the newest message: "nouveau" goes. */
static void CheckNewSeen(FormType *frm)
{
	if (gNewBelow && gTop >= MaxTop(frm)) {
		gNewBelow = false;
		DrawDetailTitle();
	}
}

static void ScrollMsgs(FormType *frm, Int16 delta)
{
	Int16 top = (Int16)gTop + delta, max = (Int16)MaxTop(frm);

	if (top > max)
		top = max;
	if (top < 0)
		top = 0;
	if ((UInt16)top == gTop)
		return;
	gTop = (UInt16)top;
	DrawMsgs(frm);
	CheckNewSeen(frm);
}

/* Sets the reply field's height (one line minimum) and gives the rest to the messages. */
static void LayoutReply(FormType *frm, Int16 h, Boolean draw)
{
	FieldType *fld = GetObject(frm, DetailReply);
	RectangleType f, m;
	Boolean atEnd = gTop >= MaxTop(frm);

	if (h < lineH)
		h = lineH;
	if (h > replyMaxH)
		h = replyMaxH;
	FldGetBounds(fld, &f);
	if (f.extent.y == h)
		return;
	f.topLeft.y = replyBottom - h;
	f.extent.y = h;
	FldSetBounds(fld, &f);
	MsgBounds(frm, &m);
	m.extent.y = f.topLeft.y - 3 - m.topLeft.y;
	FrmSetObjectBounds(frm, FrmGetObjectIndex(frm, DetailMsgs), &m);
	m.topLeft.x = 153;
	m.extent.x = 7;
	FrmSetObjectBounds(frm, FrmGetObjectIndex(frm, DetailScroll), &m);
	if (atEnd || gTop > MaxTop(frm))
		gTop = MaxTop(frm);
	if (!draw)
		return;
	RctSetRectangle(&m, 0, 16, 160, replyBottom - 16);
	WinEraseRectangle(&m, 0);
	DrawMsgs(frm);
	SclDrawScrollBar(GetObject(frm, DetailScroll));
	if (gReplyId)
		FldDrawField(fld);
}

/* (Re)builds the conversation from the store, scrolled to the newest message. keep: new data while the view is
 * open; if the user scrolled up, the view stays and the title says "nouveau" (messages only add at the end). */
static void ShowThreadText(FormType *frm, Boolean draw, Boolean keep)
{
	UInt16 field = FrmGetObjectIndex(frm, DetailReply), btn = FrmGetObjectIndex(frm, DetailReplyBtn);
	UInt16 oldCount = gLineCount, max;
	Boolean atEnd = !keep || gTop >= MaxTop(frm), hadReply = gReplyId != 0;
	RectangleType r;

	BuildThread(frm);
	max = MaxTop(frm);
	if (atEnd || gTop > max)
		gTop = max;
	else if (gLineCount > oldCount)
		gNewBelow = true;
	if (!keep)
		gNewBelow = false;
	if (gReplyId) {
		FrmShowObject(frm, field);
		FrmShowObject(frm, btn);
	} else {
		FrmHideObject(frm, field);
		FrmHideObject(frm, btn);
	}
	if (draw) {
		if (!hadReply && gReplyId) { /* the field is back over the no-reply message */
			RctSetRectangle(&r, 0, replyBottom - lineH, 160, lineH);
			WinEraseRectangle(&r, 0);
			FldDrawField(GetObject(frm, DetailReply));
		}
		DrawMsgs(frm);
		DrawNoReply();
		DrawDetailTitle();
	}
}

/* The note after an action queued for the phone; on the main form, it shows now. */
static Boolean ActionDone(Boolean queued, const Char *sent, const Char *waiting)
{
	if (!queued) {
		FrmCustomAlert(InfoAlert, TR("Too many actions waiting. Reconnect the phone first.",
		                             "Trop d'actions \xe0 envoyer. Reconnecte d'abord le t\xe9l\xe9phone."), "", "");
		return false;
	}
	if (gEng->session.state == PC_SESSION_LIVE)
		StrCopy(gNote, sent);
	else
		StrPrintF(gNote, TR("%s (%u to send)", "%s (%u \xe0 envoyer)"), waiting, gEng->saved.count);
	DrawStatus();
	return true;
}

/* ---- reply drafts: kept per thread when the conversation closes, packed at the front, oldest first ---- */

static UInt16 FindDraft(UInt32 key)
{
	UInt16 i;

	for (i = 0; i < DRAFT_MAX && gUi.drafts[i].key; i++)
		if (gUi.drafts[i].key == key)
			return i;
	return DRAFT_MAX;
}

static void DropDraft(UInt16 i)
{
	MemMove(&gUi.drafts[i], &gUi.drafts[i + 1], (Int32)(DRAFT_MAX - 1 - i) * sizeof(Draft));
	MemSet(&gUi.drafts[DRAFT_MAX - 1], sizeof(Draft), 0);
}

/* Keeps text as the thread's draft (the newest one), or drops the draft if text is empty. */
static void SetDraft(UInt32 key, const Char *text)
{
	UInt16 i = FindDraft(key);

	if (i < DRAFT_MAX)
		DropDraft(i);
	if (!text || !*text)
		return;
	if (gUi.drafts[DRAFT_MAX - 1].key)
		DropDraft(0);
	for (i = 0; gUi.drafts[i].key; i++) /* the first free slot: the last one is free now */
		;
	gUi.drafts[i].key = key;
	Copy(gUi.drafts[i].text, text, sizeof(gUi.drafts[i].text));
}

/* Puts the thread's draft back in the reply field, before the form is drawn. */
static void RestoreDraft(FormType *frm)
{
	FieldType *fld = GetObject(frm, DetailReply);
	UInt16 i = FindDraft(gThreadKey);
	RectangleType f;

	if (!gReplyId || i == DRAFT_MAX)
		return;
	FldInsert(fld, gUi.drafts[i].text, StrLen(gUi.drafts[i].text));
	FldGetBounds(fld, &f);
	LayoutReply(frm, (Int16)(FldCalcFieldHeight(gUi.drafts[i].text, (UInt16)f.extent.x) * lineH), false);
}

/* Sends the reply and keeps a copy in the conversation; the conversation stays open. */
static void Reply(FormType *frm)
{
	FieldType *fld = GetObject(frm, DetailReply);
	Char *text = FldGetTextPtr(fld);

	if (!gReplyId || !text || !*text)
		return;
	if (!EngineReply(gEng, gReplyId, text)) {
		FrmCustomAlert(InfoAlert, TR("Too many actions waiting. Reconnect the phone first.",
		                             "Trop d'actions \xe0 envoyer. Reconnecte d'abord le t\xe9l\xe9phone."), "", "");
		return;
	}
	StoreAddEcho(gDb, gReplyApp, gReplyConv, gReplySender, NowUnix(), gReplyThread, text);
	FldDelete(fld, 0, FldGetTextLength(fld));
	LayoutReply(frm, lineH, false);
	ShowThreadText(frm, false, false);
	FrmDrawForm(frm);
	DrawNoReply();
	DrawDetailTitle();
	if (gEng->session.state != PC_SESSION_LIVE)
		DrawTitleRight(TR("offline", "hors ligne"), false);
}

/* ---- thread actions ---- */

/* Deletes the thread once the user confirms: its notifications still on the phone are dismissed there, then it
 * leaves the Palm, draft included. Nothing is deleted if the phone's action queue is full. False if not deleted.
 * CBA: if the Palm reconnects before the dismissals reach the phone, its state dump brings the thread back. */
static Boolean DeleteThread(UInt32 key)
{
	UInt16 idx[THREAD_MSG_MAX], n, i;
	NotifView v;
	MemHandle h;
	UInt32 id;
	Boolean active, queued = true;
	Char name[32];

	n = ThreadMembers(gDb, key, idx, THREAD_MSG_MAX);
	if (!n || !(h = StoreLock(gDb, idx[0], &v)))
		return false;
	Copy(name, ThreadName(&v), sizeof(name));
	MemHandleUnlock(h);
	if (FrmCustomAlert(DeleteAlert, name, "", "") != 1)
		return false;
	for (i = 0; i < n && queued; i++) {
		h = StoreLock(gDb, idx[i], &v);
		if (!h)
			continue;
		id = v.hdr->id;
		active = id && (v.hdr->flags & NF_ACTIVE);
		MemHandleUnlock(h);
		if (!active)
			continue;
		queued = EngineDismiss(gEng, id);
		if (queued)
			StoreSetFlagAt(gDb, idx[i], NF_ACTIVE, false);
	}
	if (!queued)
		return ActionDone(false, "", "");
	while ((n = ThreadMembers(gDb, key, idx, THREAD_MSG_MAX)) > 0)
		for (i = n; i-- > 0;) /* highest index first: the others stay valid */
			StoreRemoveAt(gDb, idx[i]);
	SetDraft(key, NULL);
	return ActionDone(true, TR("Thread deleted", "Fil supprim\xe9"), TR("Thread deleted", "Fil supprim\xe9"));
}

/* Marks the thread's newest message from the phone unread. Only one still on the phone counts as unread. */
static Boolean MarkUnread(UInt32 key)
{
	UInt16 idx[THREAD_MSG_MAX], n, i;
	NotifView v;
	MemHandle h;
	Boolean found = false;

	n = ThreadMembers(gDb, key, idx, THREAD_MSG_MAX);
	for (i = 0; i < n && !found; i++) {
		h = StoreLock(gDb, idx[i], &v);
		if (!h)
			continue;
		found = (v.hdr->flags & NF_ACTIVE) && !(v.hdr->flags & NF_MINE);
		MemHandleUnlock(h);
		if (found)
			StoreSetFlagAt(gDb, idx[i], NF_READ, false);
	}
	return found;
}

/* Marks everything in the current tab read. */
static void MarkAllRead(void)
{
	UInt16 i, count = StoreCount(gDb);
	NotifView v;
	MemHandle h;
	Boolean mark;

	for (i = 0; i < count; i++) {
		h = StoreLock(gDb, i, &v);
		if (!h)
			continue;
		mark = !(v.hdr->flags & NF_READ) && (!gUi.tab[0] || StrCompare(gUi.tab, v.app) == 0);
		MemHandleUnlock(h);
		if (mark)
			StoreSetFlagAt(gDb, i, NF_READ, true);
	}
}

/* The most recent thread of the current tab with something unread, but skip; 0 if none. */
static UInt32 NextUnread(UInt32 skip)
{
	UInt16 i;

	BuildThreads();
	for (i = 0; i < gThreadCount; i++)
		if (gThreads[i].unread && gThreads[i].key != skip)
			return gThreads[i].key;
	return 0;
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

	return !gReplyId || !text || !*text;
}

/* Shows gThreadKey's conversation in the open form, with its draft. */
static void OpenThread(FormType *frm)
{
	FieldType *fld = GetObject(frm, DetailReply);

	gOpenKey = gThreadKey;
	gBtnSel = 0; /* the form is drawn anew */
	FldDelete(fld, 0, FldGetTextLength(fld));
	LayoutReply(frm, lineH, false);
	ShowThreadText(frm, false, false);
	RestoreDraft(frm);
	FrmCopyTitle(frm, gHeadName);
	FrmDrawForm(frm);
	DrawNoReply();
	DrawDetailTitle();
	if (gReplyId)
		FrmSetFocus(frm, FrmGetObjectIndex(frm, DetailReply));
}

/* Right with nothing typed: the next unread conversation of the tab, in place (its draft kept). */
static void NextUnreadHere(FormType *frm)
{
	UInt32 key = NextUnread(gThreadKey);

	if (!key) {
		DrawTitleRight(TR("all read", "tout est lu"), false);
		return;
	}
	SetDraft(gOpenKey, FldGetTextPtr(GetObject(frm, DetailReply)));
	gThreadKey = key;
	FrmSetFocus(frm, noFocus);
	WinEraseWindow();
	OpenThread(frm);
}

/* Moves the reply's insertion point by delta characters (the 5-way's left/right). */
static void MoveCursor(FormType *frm, Int16 delta)
{
	FieldType *fld = GetObject(frm, DetailReply);
	Int16 pos = (Int16)FldGetInsPtPosition(fld) + delta;

	if (FrmGetFocus(frm) != FrmGetObjectIndex(frm, DetailReply))
		FrmSetFocus(frm, FrmGetObjectIndex(frm, DetailReply));
	if (pos >= 0 && pos <= (Int16)FldGetTextLength(fld))
		FldSetInsPtPosition(fld, (UInt16)pos);
}

/* Frames the button id as the 5-way's selection (0: none). The selection takes the focus off the reply. */
static void SelectButton(FormType *frm, UInt16 id)
{
	RectangleType r;

	if (gBtnSel) {
		FrmGetObjectBounds(frm, FrmGetObjectIndex(frm, gBtnSel), &r);
		WinEraseRectangleFrame(boldRoundFrame, &r);
	}
	gBtnSel = id;
	if (!id)
		return;
	FrmSetFocus(frm, noFocus);
	FrmGetObjectBounds(frm, FrmGetObjectIndex(frm, id), &r);
	WinDrawRectangleFrame(boldRoundFrame, &r);
}

static void FocusReply(FormType *frm)
{
	SelectButton(frm, 0);
	FrmSetFocus(frm, FrmGetObjectIndex(frm, DetailReply));
}

static Boolean DetailHandleEvent(EventType *e)
{
	FormType *frm = FrmGetActiveForm();
	FieldType *fld;
	Boolean inField;
	WChar c;

	switch (e->eType) {
	case frmOpenEvent:
		FrmSetGadgetHandler(frm, FrmGetObjectIndex(frm, DetailMsgs), MsgsGadget);
		OpenThread(frm);
		return true;
	case frmUpdateEvent:
		FrmDrawForm(frm);
		DrawNoReply();
		DrawDetailTitle();
		if (gBtnSel)
			SelectButton(frm, gBtnSel);
		return true;
	case penDownEvent:
		if (gBtnSel)
			SelectButton(frm, 0);
		return false;
	case frmCloseEvent:
		SetDraft(gOpenKey, FldGetTextPtr(GetObject(frm, DetailReply)));
		if (gThreadText)
			MemHandleFree(gThreadText);
		gThreadText = NULL;
		return false;
	case sclRepeatEvent:
		gTop = (UInt16)e->data.sclRepeat.newValue;
		DrawMsgs(frm);
		CheckNewSeen(frm);
		return false;
	case fldHeightChangedEvent:
		fld = e->data.fldHeightChanged.pField;
		LayoutReply(frm, e->data.fldHeightChanged.newHeight, true);
		FldSetInsPtPosition(fld, e->data.fldHeightChanged.currentPos);
		return true;
	case keyDownEvent:
		/* up/down scroll the messages; down at the bottom goes into the reply field, then to the buttons
		 * (left/right between them, center or Enter presses), up comes back. Left/right move the cursor in a
		 * reply being typed, else go back and to the next unread conversation. Center sends; Enter is a new
		 * line (the Treo gives no way to tell Alt+Enter from Enter, 2026-12-06). Typing outside the field types
		 * into it. */
		inField = gReplyId && FrmGetFocus(frm) == FrmGetObjectIndex(frm, DetailReply);
		c = e->data.keyDown.chr;
		if (gBtnSel) {
			if (KeyUp(e)) {
				if (gReplyId)
					FocusReply(frm);
				else
					SelectButton(frm, 0);
				return true;
			}
			if (KeyLeft(e) || KeyRight(e)) {
				if (gReplyId)
					SelectButton(frm, gBtnSel == DetailReplyBtn ? DetailBackBtn : DetailReplyBtn);
				return true;
			}
			if (KeyCenter(e) || c == chrLineFeed || c == chrCarriageReturn) {
				CtlHitControl(GetObject(frm, gBtnSel));
				return true;
			}
			if (KeyDown(e))
				return true;
		}
		if (KeyUp(e)) {
			if (inField)
				FrmSetFocus(frm, noFocus);
			else
				ScrollMsgs(frm, -3);
			return true;
		}
		if (KeyDown(e)) {
			if (inField)
				SelectButton(frm, DetailReplyBtn);
			else if (gTop < MaxTop(frm))
				ScrollMsgs(frm, 3);
			else if (gReplyId)
				FocusReply(frm);
			else
				SelectButton(frm, DetailBackBtn);
			return true;
		}
		if ((KeyLeft(e) || KeyRight(e)) && !ReplyEmpty(frm)) {
			MoveCursor(frm, KeyLeft(e) ? -1 : 1);
			return true;
		}
		if (KeyLeft(e)) {
			FrmGotoForm(MainForm);
			return true;
		}
		if (KeyRight(e)) {
			NextUnreadHere(frm);
			return true;
		}
		if (KeyCenter(e)) {
			Reply(frm);
			return true;
		}
		if (!inField && gReplyId && !(e->data.keyDown.modifiers & commandKeyMask) &&
		    (c >= chrSpace || c == chrBackspace))
			FocusReply(frm); /* the field takes this key, FrmHandleEvent */
		break;
	case ctlSelectEvent:
		switch (e->data.ctlSelect.controlID) {
		case DetailReplyBtn:
			Reply(frm);
			if (gBtnSel)
				SelectButton(frm, gBtnSel); /* Reply redrew the form */
			return true;
		case DetailBackBtn:
			FrmGotoForm(MainForm);
			return true;
		}
		break;
	case menuEvent:
		if (e->data.menu.itemID == MenuDismiss) {
			if (DeleteThread(gThreadKey)) {
				fld = GetObject(frm, DetailReply);
				FldDelete(fld, 0, FldGetTextLength(fld)); /* or the form's close would keep it as a draft */
				FrmGotoForm(MainForm);
			}
			return true;
		}
		break;
	default:
		break;
	}
	return false;
}

/* ---- main form events ---- */

/* The selected thread, 0 if none (a note says so). */
static UInt32 SelectedKey(FormType *frm)
{
	Int16 sel = LstGetSelection(GetObject(frm, MainList));

	if (sel != noListSelection && sel < (Int16)gThreadCount)
		return gThreads[sel].key;
	Note(TR("Select a thread first", "Choisis d'abord un fil"));
	return 0;
}

static void OpenSelected(FormType *frm)
{
	Int16 sel = LstGetSelection(GetObject(frm, MainList));

	if (sel != noListSelection && sel < (Int16)gThreadCount)
		ShowThread(gThreads[sel].key);
}

static void OpenNextUnread(void)
{
	UInt32 key = NextUnread(0);

	if (key)
		ShowThread(key);
	else
		Note(TR("All read", "Tout est lu"));
}

/* After a change to the history made here (the engine's changes redraw by themselves). */
static void Redraw(void)
{
	RefreshList(true);
	DrawStatus();
}

static void Prefs(void)
{
	FormType *frm, *prev = FrmGetActiveForm();

	frm = FrmInitForm(PrefsForm);
	FrmSetActiveForm(frm);
	FrmSetControlGroupSelection(frm, 1, gUi.navTabs ? PrefNavTabs : PrefNavConv);
	if (FrmDoDialog(frm) == PrefsOkBtn)
		gUi.navTabs = FrmGetControlValue(frm, FrmGetObjectIndex(frm, PrefNavTabs)) != 0;
	FrmDeleteForm(frm);
	FrmSetActiveForm(prev);
}

static Boolean MainHandleEvent(EventType *e)
{
	FormType *frm = FrmGetActiveForm();
	ListType *lst;
	UInt32 key;
	WChar c;

	switch (e->eType) {
	case frmOpenEvent:
		LstSetDrawFunction(GetObject(frm, MainList), DrawRow);
		LayoutMain(frm, true);
		RefreshList(false);
		FrmDrawForm(frm);
		DrawStatus();
		return true;
	case frmUpdateEvent:
		FrmDrawForm(frm);
		DrawStatus();
		return true;
	case penDownEvent:
		if (e->screenY < 14 && e->screenX >= gTriggerX) { /* the tab trigger */
			PickTab(frm);
			return true;
		}
		break;
	case lstSelectEvent:
		OpenSelected(frm);
		return true;
	case sclRepeatEvent:
		lst = GetObject(frm, MainList);
		LstSetTopItem(lst, e->data.sclRepeat.newValue);
		LstDrawList(lst);
		return false;
	case keyDownEvent:
		/* left/right: open and back (right opens here, left comes back from the conversation), or switch tabs */
		c = e->data.keyDown.chr;
		if (KeyCenter(e) || (KeyRight(e) && !gUi.navTabs)) {
			OpenSelected(frm);
			return true;
		}
		if ((KeyLeft(e) || KeyRight(e)) && gUi.navTabs) {
			CycleTab(frm, KeyLeft(e) ? -1 : 1);
			return true;
		}
		if (KeyUp(e)) {
			MoveSelection(frm, -1);
			return true;
		}
		if (KeyDown(e)) {
			MoveSelection(frm, 1);
			return true;
		}
		if (c == chrSpace) {
			OpenNextUnread();
			return true;
		}
		if (c == chrBackspace) {
			if ((key = SelectedKey(frm)) != 0 && DeleteThread(key))
				Redraw();
			return true;
		}
		break;
	case menuEvent:
		switch (e->data.menu.itemID) {
		case MenuTabs:
			PickTab(frm);
			return true;
		case MenuNextUnread:
			OpenNextUnread();
			return true;
		case MenuUnread:
			if ((key = SelectedKey(frm)) == 0)
				return true;
			if (MarkUnread(key))
				Redraw();
			else
				Note(TR("Notification already dismissed", "Notification d\xe9j\xe0 ferm\xe9\x65"));
			return true;
		case MenuAllRead:
			MarkAllRead();
			Redraw();
			return true;
		case MenuDismissList:
			if ((key = SelectedKey(frm)) != 0 && DeleteThread(key))
				Redraw();
			return true;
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
		case MenuPrefs:
			Prefs();
			FrmUpdateForm(MainForm, frmRedrawUpdateCode);
			return true;
		case MenuClear:
			if (FrmAlert(ClearAlert) == 1) {
				StoreClear(gDb);
				gUi.tab[0] = 0;
				MemSet(gUi.drafts, sizeof(gUi.drafts), 0);
				Redraw();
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

static Boolean gMenuUp; /* from menuOpenEvent until the form's window is entered again */

/* False while a menu (or anything else with its own window) is up over the form. MenuHandleEvent did not take
 * the 5-way with the menu open (2026-12-06): the keys reached the list behind it. Measured on the Treo: the
 * form's winExitEvent comes after the first key with the menu open, so menuOpenEvent marks it first. */
static Boolean FormInFront(void)
{
	FormType *frm = FrmGetActiveForm();

	return frm && !gMenuUp && WinGetActiveWindow() == FrmGetWindowHandle(frm);
}

static void TrackMenu(const EventType *e)
{
	FormType *frm = FrmGetActiveForm();

	if (e->eType == menuOpenEvent)
		gMenuUp = true;
	else if ((e->eType == winEnterEvent && frm && e->data.winEnter.enterWindow == FrmGetWindowHandle(frm)) ||
	         e->eType == menuEvent || e->eType == frmOpenEvent)
		gMenuUp = false; /* menuEvent, frmOpenEvent: the menu is gone for sure, the 5-way never stays stuck */
}

/* 5-way and arrow keys go to the form before the system: SysHandleEvent may take them for its own focus
 * navigation (hypothesis: the 5-way did nothing on the Treo with the system first). */
static Boolean IsNavKey(const EventType *e)
{
	WChar c = e->data.keyDown.chr;

	return IsFiveWayNavEvent(e) || c == vchrPageUp || c == vchrPageDown || (c >= chrLeftArrow && c <= chrDownArrow) ||
	       (c >= vchrRockerUp && c <= vchrRockerCenter);
}

static void AppEventLoop(void)
{
	EventType e;
	UInt16 err;
	Boolean more, cleared = false;

	do {
		/* The engine's callbacks run inside EvtGetEvent/SysHandleEvent and wake it (EvtWakeup) when something
		 * changed: no polling, except for the emulator's stand-in link. */
		more = LinkPoll(&gEng->link);
		EvtGetEvent(&e, more || gAutoConnect ? 1 : evtWaitForever);
		/* a tap or key clears the note. The redraw may move the list (status line hidden): it waits until the
		 * events the tap queued (lstEnterEvent, which reads the list's bounds) are handled */
		if ((e.eType == penDownEvent || e.eType == keyDownEvent) && gNote[0]) {
			gNote[0] = 0;
			cleared = true;
		}
		TrackMenu(&e);
		if (e.eType == keyDownEvent && IsNavKey(&e) && !FormInFront()) {
			/* a menu is open: the standard order, the system first. On the Treo it turns the 5-way into menu
			 * moves; MenuHandleEvent alone closes the menu on page up/down (2026-12-06, as Space Trader shows) */
			if (!SysHandleEvent(&e))
				MenuHandleEvent(NULL, &e, &err);
		} else if (e.eType == keyDownEvent && IsNavKey(&e)) {
			if (!FrmDispatchEvent(&e))
				SysHandleEvent(&e);
		} else if (!SysHandleEvent(&e) && !MenuHandleEvent(NULL, &e, &err) && !AppHandleEvent(&e)) {
			FrmDispatchEvent(&e);
		}
		if (cleared && !EvtEventAvail()) {
			cleared = false;
			if (!gNote[0])
				DrawStatus();
		}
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
				ShowThreadText(FrmGetActiveForm(), true, true);
			}
		}
	} while (e.eType != appStopEvent);
}

UInt32 PilotMain(UInt16 cmd, MemPtr cmdPBP, UInt16 launchFlags)
{
	UInt16 size;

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
		FrmCustomAlert(InfoAlert, TR("Could not open the history.", "Impossible d'ouvrir l'historique."), "", "");
		if (gDb)
			DmCloseDatabase(gDb);
		return 0;
	}
	size = sizeof(gUi);
	if (PrefGetAppPreferences(appCreator, prefUi, &gUi, &size, true) != prefVersion || size != sizeof(gUi))
		MemSet(&gUi, sizeof(gUi), 0);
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
	FrmCloseAllForms(); /* the open conversation's draft goes into gUi */
	PrefSetAppPreferences(appCreator, prefUi, prefVersion, &gUi, sizeof(gUi), true);
	gEng->uiDb = NULL;
	EngineFree(gEng); /* only if offline: a running engine stays */
	DmCloseDatabase(gDb);
	return 0;
}
