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
/* CBA: temporary, shows the last key's codes (status line, conversation title row) to find what the Treo's
 * 5-way sends. Off once the navigation is confirmed on the device. */
#define debugKeys 1

static Engine *gEng;            /* running (system-owned) or offline (ours) */
static DmOpenRef gDb;           /* the history, open while the app runs; the engine writes through it */
static UInt32 gSeenChanges;     /* gEng->changes last drawn */
static Char gNote[48];          /* replaces the status line until the next tap or key */
static Char gKeyDebug[48];
static Boolean gAutoConnect;    /* restart the engine once the main form is on screen */
static Thread gThreads[THREAD_MAX];
static UInt16 gThreadCount;

/* ---- conversation layout: one header line per message ("who<TAB>when"), then its wrapped body ---- */

#define LINES_MAX 600 /* CBA: wrapped lines kept; THREAD_MSG_MAX messages rarely reach it, the rest is cut */
#define lineH 11      /* stdFont and boldFont line height */
#define headGap 3     /* space above each message but the first */
#define mineIndent 20 /* the user's own messages: right-aligned, narrower */

enum { LINE_HEAD = 0, LINE_BODY };

typedef struct {
	UInt16 off, len;   /* into gThreadText */
	UInt8 kind, mine;
} MsgLine;

static UInt32 gThreadKey;       /* thread shown by DetailForm */
static MemHandle gThreadText;   /* per message: "who<TAB>when", NUL, body, NUL */
static MsgLine gLines[LINES_MAX];
static UInt16 gLineCount, gTop;
static UInt32 gReplyId;         /* newest notification of the thread that takes a reply, 0 if none */
static Char gReplyApp[32], gReplyConv[64], gReplySender[64]; /* where a reply's local copy goes */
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

/* Text at the right end of the title row, past the title tab (the app name, unread count, key debug). */
static void DrawTitleRight(const Char *s)
{
	RectangleType r;
	FormType *frm = FrmGetActiveForm();
	const Char *title = FrmGetTitle(frm);
	Coord tab, w;

	FntSetFont(boldFont);
	tab = (title ? FntCharsWidth(title, StrLen(title)) : 0) + 12;
	FntSetFont(stdFont);
	w = FntCharsWidth(s, StrLen(s));
	if (w > 160 - tab)
		w = 160 - tab;
	RctSetRectangle(&r, tab, 0, 160 - tab, 13);
	WinEraseRectangle(&r, 0);
	WinDrawTruncChars(s, StrLen(s), 160 - w - 1, 1, w);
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
	const Char *name = gEng->config.phoneName[0] ? gEng->config.phoneName : "t\xe9l\xe9phone";

	if (gNote[0]) {
		StrCopy(s, gNote);
		return;
	}
	if (!gEng->config.hasPhone)
		StrCopy(s, "Aucun t\xe9l\xe9phone (Menu)");
	else if (!gEng->running)
		StrPrintF(s, "D\xe9\x63onnect\xe9 de %s (Menu)", name);
	else if (gEng->link.state == LINK_CONNECTING)
		StrPrintF(s, "Connexion \xe0 %s...", name);
	else if (gEng->link.state == LINK_OPEN && gEng->session.state == PC_SESSION_LIVE)
		StrPrintF(s, "Connect\xe9 \xe0 %s", name);
	else if (gEng->link.state == LINK_OPEN)
		StrPrintF(s, "Synchronisation avec %s...", name);
	else
		StrPrintF(s, "Pas de liaison avec %s (%x)", name, gEng->link.lastErr);
	if (gEng->saved.count)
		StrPrintF(s + StrLen(s), ", %u en attente", gEng->saved.count);
}

static void DrawStatus(void)
{
	RectangleType r;
	Char s[80];
	UInt16 i, unread = 0;

	if (FrmGetActiveFormID() != MainForm)
		return;
	StatusText(s);
	RctSetRectangle(&r, 0, 15, 160, 12);
	WinEraseRectangle(&r, 0);
	FntSetFont(stdFont);
	WinDrawTruncChars(s, StrLen(s), 2, 15, 156);
	for (i = 0; i < gThreadCount; i++)
		unread += gThreads[i].unread;
	s[0] = 0;
	if (unread)
		StrPrintF(s, "%u non lu%s", unread, unread > 1 ? "s" : "");
	DrawTitleRight(s);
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
	Cat(who, (v.hdr->flags & NF_MINE) ? ": Moi: " : ": ", 7);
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
	Boolean mine;

	MsgBounds(frm, &r);
	n = ThreadMembers(gDb, gThreadKey, idx, THREAD_MSG_MAX);
	gReplyId = 0;
	gLineCount = 0;
	for (i = 0; i < n; i++) {
		h = StoreLock(gDb, idx[i], &v);
		if (!h)
			continue;
		if (i == 0) {
			Copy(gHeadName, ThreadName(&v), sizeof(gHeadName));
			Copy(gHeadApp, v.app, sizeof(gHeadApp));
		}
		if (!gReplyId && (v.hdr->flags & NF_REPLY) && (v.hdr->flags & NF_ACTIVE) && !(v.hdr->flags & NF_MINE)) {
			gReplyId = v.hdr->id;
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
		StrCopy(s, mine ? "Moi" : *v.sender ? v.sender : v.app);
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
	DrawTitleRight(debugKeys && gKeyDebug[0] ? gKeyDebug : gHeadApp);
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
}

#define replyBottom 144 /* the reply field grows upwards from here */
#define replyMaxH 44    /* 4 lines */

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

/* (Re)builds the conversation from the store, scrolled to the newest message. */
static void ShowThreadText(FormType *frm, Boolean draw)
{
	UInt16 field = FrmGetObjectIndex(frm, DetailReply), btn = FrmGetObjectIndex(frm, DetailReplyBtn);

	BuildThread(frm);
	gTop = MaxTop(frm);
	if (gReplyId) {
		FrmShowObject(frm, field);
		FrmShowObject(frm, btn);
	} else {
		FrmHideObject(frm, field);
		FrmHideObject(frm, btn);
	}
	if (draw) {
		DrawMsgs(frm);
		DrawDetailTitle();
	}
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

/* Sends the reply and keeps a copy in the conversation; the conversation stays open. */
static void Reply(FormType *frm)
{
	FieldType *fld = GetObject(frm, DetailReply);
	Char *text = FldGetTextPtr(fld);

	if (!gReplyId || !text || !*text)
		return;
	if (!EngineReply(gEng, gReplyId, text)) {
		FrmCustomAlert(InfoAlert, "Trop d'actions en attente du t\xe9l\xe9phone. Connectez-vous d'abord.", "", "");
		return;
	}
	StoreAddEcho(gDb, gReplyApp, gReplyConv, gReplySender, NowUnix(), text);
	FldDelete(fld, 0, FldGetTextLength(fld));
	LayoutReply(frm, lineH, false);
	ShowThreadText(frm, false);
	FrmDrawForm(frm);
	DrawDetailTitle();
	if (gEng->session.state != PC_SESSION_LIVE)
		DrawTitleRight("en attente");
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
		active = id && (v.hdr->flags & NF_ACTIVE);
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

	return !gReplyId || !text || !*text;
}

static Boolean DetailHandleEvent(EventType *e)
{
	FormType *frm = FrmGetActiveForm();
	FieldType *fld;

	switch (e->eType) {
	case frmOpenEvent:
		FrmSetGadgetHandler(frm, FrmGetObjectIndex(frm, DetailMsgs), MsgsGadget);
		ShowThreadText(frm, false);
		FrmCopyTitle(frm, gHeadName);
		FrmDrawForm(frm);
		DrawDetailTitle();
		if (gReplyId)
			FrmSetFocus(frm, FrmGetObjectIndex(frm, DetailReply));
		return true;
	case frmUpdateEvent:
		FrmDrawForm(frm);
		DrawDetailTitle();
		return true;
	case frmCloseEvent:
		if (gThreadText)
			MemHandleFree(gThreadText);
		gThreadText = NULL;
		return false;
	case sclRepeatEvent:
		gTop = (UInt16)e->data.sclRepeat.newValue;
		DrawMsgs(frm);
		return false;
	case fldHeightChangedEvent:
		fld = e->data.fldHeightChanged.pField;
		LayoutReply(frm, e->data.fldHeightChanged.newHeight, true);
		FldSetInsPtPosition(fld, e->data.fldHeightChanged.currentPos);
		return true;
	case keyDownEvent:
		/* up/down scroll the messages; left goes back unless a reply is being typed (it moves the cursor
		 * then); center sends the reply */
		if (KeyUp(e)) {
			ScrollMsgs(frm, -3);
			return true;
		}
		if (KeyDown(e)) {
			ScrollMsgs(frm, 3);
			return true;
		}
		if (KeyLeft(e) && ReplyEmpty(frm)) {
			FrmGotoForm(MainForm);
			return true;
		}
		if (KeyCenter(e)) {
			Reply(frm);
			return true;
		}
		break;
	case ctlSelectEvent:
		switch (e->data.ctlSelect.controlID) {
		case DetailReplyBtn:
			Reply(frm);
			return true;
		case DetailBackBtn:
			FrmGotoForm(MainForm);
			return true;
		}
		break;
	case menuEvent:
		if (e->data.menu.itemID == MenuDismiss) {
			DismissThread();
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
		if (KeyCenter(e) || KeyRight(e)) { /* right opens, as left goes back */
			OpenSelected(frm);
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
				DrawStatus();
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

/* 5-way and arrow keys go to an open menu, then the form, before the system: SysHandleEvent may take them for
 * its own focus navigation (hypothesis: the 5-way did nothing on the Treo with the system first). */
static Boolean IsNavKey(const EventType *e)
{
	WChar c = e->data.keyDown.chr;

	return IsFiveWayNavEvent(e) || c == vchrPageUp || c == vchrPageDown || (c >= chrLeftArrow && c <= chrDownArrow) ||
	       (c >= vchrRockerUp && c <= vchrRockerCenter);
}

static void ShowKey(const EventType *e, Char who)
{
	if (!debugKeys)
		return;
	StrPrintF(gKeyDebug, "%c %x %x %x", who, e->data.keyDown.chr, e->data.keyDown.keyCode, e->data.keyDown.modifiers);
	if (FrmGetActiveFormID() == MainForm)
		Note(gKeyDebug);
	else if (FrmGetActiveFormID() == DetailForm)
		DrawDetailTitle();
}

static void AppEventLoop(void)
{
	EventType e;
	UInt16 err;
	Boolean more, nav;

	do {
		/* The engine's callbacks run inside EvtGetEvent/SysHandleEvent and wake it (EvtWakeup) when something
		 * changed: no polling, except for the emulator's stand-in link. */
		more = LinkPoll(&gEng->link);
		EvtGetEvent(&e, more || gAutoConnect ? 1 : evtWaitForever);
		if ((e.eType == penDownEvent || e.eType == keyDownEvent) && gNote[0]) {
			gNote[0] = 0;
			DrawStatus();
		}
		nav = e.eType == keyDownEvent && IsNavKey(&e);
		if (nav) {
			if (MenuHandleEvent(NULL, &e, &err)) /* an open menu takes the 5-way first */
				ShowKey(&e, 'M');
			else if (FrmDispatchEvent(&e))
				ShowKey(&e, 'F');
			else
				ShowKey(&e, SysHandleEvent(&e) ? 'S' : '-');
		} else {
			if (e.eType == keyDownEvent && e.data.keyDown.chr >= 0x100)
				ShowKey(&e, 'v'); /* other virtual keys: see what else the Treo sends */
			if (!SysHandleEvent(&e) && !MenuHandleEvent(NULL, &e, &err) && !AppHandleEvent(&e))
				FrmDispatchEvent(&e);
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
