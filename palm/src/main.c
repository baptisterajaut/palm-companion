/* Palm Companion: the phone's notifications on the Palm, with quick replies.
 * Main form: status line and notification history. Detail form: one notification, reply, dismiss. */
#include <PalmOS.h>
#include <HsNavCommon.h> /* HsExt.h uses its types without including it */
#include <HsExt.h>
#include <TonesLibTypes.h> /* TonesLib.h needs it first, and the pre-OS 5 CharPtr type */
typedef Char *CharPtr;
#include <TonesLib.h>

#include "app.h"
#include "link.h"
#include "resource.h"
#include "session.h"
#include "store.h"

#define unixToPalm 2082844800UL /* seconds from 1904-01-01 to 1970-01-01 */

/* Treo: hsNotifyRemSleepRequestEvent is broadcast after the sleep request; deferring it gives "REM sleep",
 * screen off while the app keeps running (HsCreators.h:472-484, sample PalmOne/Samples/_REMTimer). */

typedef struct {
	BtLibDeviceAddressType phone;
	UInt8 hasPhone;
	UInt8 pad;
	Int32 tzOffsetMin; /* last offset the phone gave, for showing times */
} AppConfig;

/* Statics, not locals: the Palm stack is only a few KB. */
static pc_saved gSaved;
static pc_session gSession;
static pc_lines gLines;
static AppConfig gConfig;
static Char gStatus[48];
static Boolean gDirty;          /* the store changed: redraw the list */
static UInt32 gDetailId;        /* notification shown by DetailForm */
static MemHandle gDetailRec;    /* its record, copied */
static UInt8 gRx[256];
static Boolean gAutoConnect;    /* connect once the main form is on screen */
static Boolean gWantLink;       /* the user wants the link up: reconnect when it drops */
static UInt8 gLinkState;        /* last LinkState() seen by WatchLink */
static UInt32 gRetryAt;         /* tick count of the next reconnect attempt, 0 if none */
static UInt16 gRetryDelay;      /* seconds, doubled after each failure */

#define retryMin 15
#define retryMax 300 /* CBA: fixed backoff ceiling; tune once real battery numbers exist */

static void *GetObject(FormType *frm, UInt16 id)
{
	return FrmGetObjectPtr(frm, FrmGetObjectIndex(frm, id));
}

/* ---- persistence ---- */

static void SaveSession(void)
{
	/* only the used part of the queue */
	UInt16 size = (UInt16)((Char *)&gSaved.queue[gSaved.count] - (Char *)&gSaved);
	PrefSetAppPreferences(appCreator, prefSession, prefVersion, &gSaved, size, true);
}

static void SaveConfig(void)
{
	PrefSetAppPreferences(appCreator, prefConfig, prefVersion, &gConfig, sizeof(gConfig), true);
}

static void LoadPrefs(void)
{
	UInt16 size = sizeof(gSaved);

	MemSet(&gSaved, sizeof(gSaved), 0);
	if (PrefGetAppPreferences(appCreator, prefSession, &gSaved, &size, true) != prefVersion)
		MemSet(&gSaved, sizeof(gSaved), 0);
	if (gSaved.count > PC_QUEUE_MAX)
		gSaved.count = 0;
	size = sizeof(gConfig);
	MemSet(&gConfig, sizeof(gConfig), 0);
	if (PrefGetAppPreferences(appCreator, prefConfig, &gConfig, &size, true) != prefVersion)
		MemSet(&gConfig, sizeof(gConfig), 0);
}

/* ---- main form ---- */

static void DrawStatus(void)
{
	RectangleType r;

	if (FrmGetActiveFormID() != MainForm)
		return;
	RctSetRectangle(&r, 0, 15, 160, 12);
	WinEraseRectangle(&r, 0);
	FntSetFont(stdFont);
	WinDrawTruncChars(gStatus, StrLen(gStatus), 2, 15, 156);
}

static void SetStatus(const Char *s)
{
	StrNCopy(gStatus, s, sizeof(gStatus) - 1);
	gStatus[sizeof(gStatus) - 1] = 0;
	DrawStatus();
}

/* "14:05" for today, the date otherwise. */
static void FormatWhen(UInt32 posted, Char *out)
{
	DateTimeType when, now;

	TimSecondsToDateTime(posted + unixToPalm + gConfig.tzOffsetMin * 60, &when);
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
	MemHandle h = StoreLock((UInt16)item, &v);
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

	gDirty = false;
	if (FrmGetActiveFormID() != MainForm)
		return;
	lst = GetObject(frm, MainList);
	LstSetListChoices(lst, NULL, (Int16)StoreCount());
	LstSetSelection(lst, noListSelection);
	if (draw)
		LstDrawList(lst);
}

static void ShowConnectLabel(void)
{
	FormType *frm = FrmGetActiveForm();

	if (FrmGetActiveFormID() == MainForm)
		CtlSetLabel(GetObject(frm, MainConnectBtn), gWantLink ? "D\xe9\x63onnecter" : "Connecter");
}

/* ---- link ---- */

static void LinkDown(const Char *why)
{
	Char msg[48];

	LinkClose();
	pc_session_stop(&gSession);
	StrCopy(msg, why);
	if (gSaved.count)
		StrPrintF(msg + StrLen(msg), ", %u en attente", gSaved.count);
	SetStatus(msg);
	ShowConnectLabel();
}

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
	gConfig.phone = addr;
	gConfig.hasPhone = 1;
	SaveConfig();
	return true;
}

static void ScheduleRetry(void)
{
	gRetryAt = TimGetTicks() + (UInt32)gRetryDelay * SysTicksPerSecond();
	if (!gRetryAt)
		gRetryAt = 1;
	gRetryDelay = gRetryDelay * 2 > retryMax ? retryMax : gRetryDelay * 2;
}

/* Starts connecting in the background: no dialog, WatchLink follows it. */
static void Connect(void)
{
	Char msg[48];
	Err err;

	if (!gConfig.hasPhone && !PickPhone())
		return;
	gWantLink = true;
	gRetryAt = 0;
	err = LinkStart(&gConfig.phone);
	if (err) {
		StrPrintF(msg, "Bluetooth indisponible (%x)", err);
		SetStatus(msg);
		ScheduleRetry();
	} else {
		SetStatus("Connexion...");
	}
	gLinkState = LinkState();
	ShowConnectLabel();
}

static void UserDisconnect(void)
{
	gWantLink = false;
	gRetryAt = 0;
	LinkDown("D\xe9\x63onnect\xe9");
	gLinkState = LinkState();
}

static void LinkLost(void)
{
	Char msg[40];

	StrPrintF(msg, gLinkState == LINK_OPEN ? "Liaison perdue (%x)" : "Pas de liaison (%x)", LinkLastError());
	LinkDown(msg);
	gLinkState = LinkState();
	if (gWantLink)
		ScheduleRetry();
}

/* Follows the link: session start when it opens, retry when it fails. */
static void WatchLink(void)
{
	UInt8 st = LinkState();

	if (st == LINK_FAILED) {
		LinkLost();
		return;
	}
	if (st == LINK_OPEN && gLinkState != LINK_OPEN) {
		gLinkState = st;
		gRetryDelay = retryMin;
		pc_lines_init(&gLines);
		StoreDumpBegin();
		SetStatus("Connect\xe9, synchronisation...");
		pc_session_start(&gSession, "Palm");
		return;
	}
	gLinkState = st;
	if (gWantLink && st == LINK_IDLE && gRetryAt && TimGetTicks() >= gRetryAt)
		Connect();
}

/* EvtGetEvent timeout: BtLib callbacks only run while the loop turns. */
static Int32 LoopTimeout(void)
{
	UInt8 st = LinkState();
	UInt32 now;

	if (st == LINK_CONNECTING || st == LINK_OPEN || gAutoConnect)
		return SysTicksPerSecond() / 20; /* CBA: 50 ms polling while linked; costs battery only while awake */
	if (gRetryAt) {
		now = TimGetTicks();
		return gRetryAt > now ? (Int32)(gRetryAt - now) : 1;
	}
	return evtWaitForever;
}

/* Feeds what the phone sent to the session. */
static void PumpLink(void)
{
	UInt16 n, i;

	while (LinkIsOpen()) {
		n = LinkRead(gRx, sizeof(gRx));
		if (n == 0)
			return;
		for (i = 0; i < n; i++)
			if (pc_lines_push(&gLines, gRx[i]) == PC_LINE_READY)
				pc_session_line(&gSession, gLines.buf, gLines.len);
	}
}

/* ---- session hooks (core/session.h) ---- */

void pc_host_send(const char *line, uint16_t len)
{
	if (!LinkSend(line, len))
		LinkLost();
}

void pc_host_close(const char *reason)
{
	LinkDown(reason);
}

void pc_host_time(uint32_t now, int32_t tz)
{
	UInt32 palm = now + unixToPalm + tz * 60, mine = TimGetSeconds();

	gConfig.tzOffsetMin = tz;
	SaveConfig();
	/* A SIM-less Treo has no network time: the phone's clock is the best one around. */
	if (palm > mine + 60 || mine > palm + 60)
		TimSetSeconds(palm);
}

/* ---- alerts (Attention Manager, AttentionMgr.h:163) ---- */

/* CBA: test mode, every live notification raises an insistent alert (dialog + sound), even with Palm Companion
 * on screen. Target: nothing when Palm Companion is on screen, subtle (no screen) when the Treo screen is off,
 * a dialog when another app is in use (needs the link to outlive the app: launcher or background work). */
#define alertAlwaysInsistent 0
#define maxAlerts 16

static Boolean gTreo;              /* HsExt present (HsExtCommon.h:189) */
static UInt32 gAlerts[maxAlerts];  /* notification ids with a pending attention item */
static UInt16 gAsleepCount, gAsleepShown; /* live notifications handled while the screen was off */

static Boolean DisplayOn(void)
{
	UInt32 on = 1;

	if (gTreo)
		HsAttrGet(hsAttrDisplayOn, 0, &on); /* HsExtCommon.h:502 */
	return on != 0;
}

static UInt16 gTones;              /* Tones Library refNum, 0 if not open */
static Boolean gLedOn;             /* "new message" LED lit while the screen was off */
static Char gToneDiag[40];         /* CBA: diagnostic of the last tone attempt, shown on wake; remove once tones work */

/* The Treo's SMS tone with the user's SMS sound settings (TonesLib.h:183 and :109, TonesLibTypes.h:258-291),
 * vibrating per the ring switch position (HsExtCommon.h:503). */
static void PlayMessageTone(void)
{
	SoundPreference p;
	UInt32 ring = hsAttrRingSwitchLoud;
	Boolean loud, vibrate;
	UInt16 state;
	Err err;

	if (!gTones) {
		/* like PalmOne/Samples/_RingTone (RingTone.c:405-410): no TonesLibOpen */
		if (SysLibFind(tonesLibName, &gTones) && SysLibLoad(tonesLibType, tonesLibCreator, &gTones))
			gTones = 0;
	}
	if (!gTones) {
		StrCopy(gToneDiag, "tones: pas de lib");
		return;
	}
	MemSet(&p, sizeof(p), 0);
	err = TonesLibGetSoundPrefs(gTones, soundPrefTypeSMS, &p);
	HsAttrGet(hsAttrRingSwitch, 0, &ring);
	loud = ring == hsAttrRingSwitchLoud;
	StrPrintF(gToneDiag, "p%x a%uL%uv%u %u%u", err, (UInt16)p.tonePrefs.smsSoundPrefs.msgAlert, (UInt16)loud,
	          (UInt16)p.soundOnVolume, (UInt16)p.soundOnVibrate, (UInt16)p.soundOffVibrate);
	if (err || !p.tonePrefs.smsSoundPrefs.msgAlert)
		return;
	vibrate = loud ? p.soundOnVibrate : p.soundOffVibrate;
	/* REM sleep primes the auto-off timer to expire soon (HsCreators.h:479-483); its sleep request cut the tone
	 * after half a second (0x0809 sndErrInterrupted). Hypothesis: a fresh timer lets the tone finish. */
	EvtResetAutoOffTimer();
	err = TonesLibPlayTone(gTones, p.tonePrefs.smsSoundPrefs.messageTone, 1, loud ? p.soundOnVolume : toneVolumeOff,
	                       vibrate ? toneVibrateSMS : toneVibrateNone, true); /* blocking, as RingTone.c:227; non-blocking gave 0x9009 NotAllowed */
	StrPrintF(gToneDiag + StrLen(gToneDiag), " t%x", err);
	if (vibrate) {
		/* CBA: also the vibrator directly, until we know whether a muted tone vibrates by itself */
		state = kIndicatorAlertSMS;
		err = HsIndicatorState(2, kIndicatorTypeVibrator, &state);
		StrPrintF(gToneDiag + StrLen(gToneDiag), " b%x", err);
	}
}

/* LED on as for a new SMS until the screen comes back (HsExt.h:572). */
static void MessageLed(Boolean on)
{
	UInt16 state = on ? kIndicatorAlertSMS : kIndicatorAlertNone;

	if (gTreo && on != gLedOn)
		HsIndicatorState(kIndicatorCountForever, kIndicatorTypeLed, &state);
	gLedOn = on;
}

static void ForgetAlert(UInt32 id)
{
	UInt16 card, i;
	LocalID db;

	SysCurAppDatabase(&card, &db);
	for (i = 0; i < maxAlerts; i++)
		if (gAlerts[i] == id) {
			AttnForgetIt(card, db, id);
			gAlerts[i] = 0;
		}
}

static void Alert(UInt32 id)
{
	UInt16 card, i;
	LocalID db;
	Boolean on = DisplayOn();
	AttnLevelType level = on ? kAttnLevelInsistent : kAttnLevelSubtle;

	if (!on)
		gAsleepCount++;
	if (!alertAlwaysInsistent) {
		/* screen off: the SMS tone and LED, the screen stays off; on screen: the list is enough */
		if (!on && gTreo) {
			PlayMessageTone();
			MessageLed(true);
		}
		return;
	}
	if (alertAlwaysInsistent)
		level = kAttnLevelInsistent;
	for (i = 0; i < maxAlerts && gAlerts[i]; i++)
		;
	if (i == maxAlerts) {
		ForgetAlert(gAlerts[0]); /* CBA: past 16 pending alerts the oldest goes */
		i = 0;
	}
	gAlerts[i] = id;
	SysCurAppDatabase(&card, &db);
	AttnGetAttention(card, db, id, NULL, level, kAttnFlagsUseUserSettings, 0, 0);
}

static void ForgetAllAlerts(void)
{
	UInt16 i;

	for (i = 0; i < maxAlerts; i++)
		if (gAlerts[i])
			ForgetAlert(gAlerts[i]);
}

/* One attention item: who on the first line, what on the next ones (list rows get just the first). */
static void DrawAlert(UInt32 id, RectangleType *b, Boolean detail)
{
	NotifView v;
	UInt16 index = StoreFind(id);
	MemHandle h = index == STORE_NONE ? NULL : StoreLock(index, &v);
	Coord x = b->topLeft.x + (detail ? 0 : kAttnListTextOffset), w = b->extent.x - (x - b->topLeft.x), y;
	const Char *s, *who;
	UInt16 n;

	if (!h)
		return;
	who = *v.sender ? v.sender : v.app;
	FntSetFont(boldFont);
	WinDrawTruncChars(who, StrLen(who), x, b->topLeft.y, w);
	FntSetFont(stdFont);
	if (!detail) {
		x += FntCharsWidth(who, StrLen(who)) + 4;
		if (x < b->topLeft.x + b->extent.x)
			WinDrawTruncChars(v.body, LineLen(v.body), x, b->topLeft.y, b->topLeft.x + b->extent.x - x);
	} else {
		s = v.body;
		for (y = b->topLeft.y + 12; *s && y + 11 <= b->topLeft.y + b->extent.y; y += 11) {
			n = FntWordWrap(s, w);
			WinDrawChars(s, n && (s[n - 1] == '\n') ? n - 1 : n, x, y);
			if (!n)
				break;
			s += n;
		}
	}
	MemHandleUnlock(h);
}

/* sysAppLaunchCmdAttention, with globals (the app is running: alerts are forgotten when it quits). */
static void AttentionCommand(AttnLaunchCodeArgsType *a)
{
	switch (a->command) {
	case kAttnCommandDrawDetail:
		DrawAlert(a->userData, &a->commandArgsP->drawDetail.bounds, true);
		break;
	case kAttnCommandDrawList:
		DrawAlert(a->userData, &a->commandArgsP->drawList.bounds, false);
		break;
	case kAttnCommandPlaySound:
		SndPlaySystemSound(sndAlarm); /* CBA: system alarm sound; a chosen tone later */
		break;
	case kAttnCommandGoThere:
		ForgetAlert(a->userData);
		gDetailId = a->userData;
		StoreSetFlag(gDetailId, NF_READ, true);
		FrmGotoForm(DetailForm);
		break;
	case kAttnCommandGotIt:
		ForgetAlert(a->userData);
		break;
	default:
		break;
	}
}

void pc_host_notif(uint32_t id, const char *app, const char *conversation, const char *sender, uint32_t posted,
                   uint8_t canReply, const char *body)
{
	Boolean fresh = gSession.state == PC_SESSION_LIVE && StoreFind(id) == STORE_NONE;

	StorePut(id, app, conversation, sender, posted, canReply, body);
	gDirty = true;
	/* A notification arriving live (not the state dump) buzzes the Palm. Also tells whether this code runs
	 * while the Treo sleeps with the link up. CBA: always on; a per-app or quiet-hours setting later. */
	if (fresh)
		Alert(id);
}

void pc_host_notif_del(uint32_t id)
{
	StoreSetFlag(id, NF_ACTIVE, false);
	gDirty = true;
}

void pc_host_dump_end(void)
{
	StoreDumpEnd();
	gDirty = true;
	SetStatus("Connect\xe9");
}

void pc_host_call(const char *state, const char *name, const char *number)
{
	(void)state; (void)name; (void)number; /* CBA: calls come in phase 5 */
}

void pc_host_acked(uint32_t seq)
{
	(void)seq;
}

void pc_host_saved_changed(void)
{
	SaveSession();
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
	TimSecondsToDateTime(v.hdr->posted + unixToPalm + gConfig.tzOffsetMin * 60, &dt);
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
	UInt16 index = StoreFind(gDetailId), off, len;
	Boolean canReply;

	ForgetAlert(gDetailId);
	gDetailRec = index == STORE_NONE ? NULL : StoreCopy(index);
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
	if (gSession.state == PC_SESSION_LIVE)
		StrCopy(msg, sent);
	else
		StrPrintF(msg, "%s (%u en attente)", waiting, gSaved.count);
	StrCopy(gStatus, msg);
	FrmGotoForm(MainForm);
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
			StoreSetFlag(gDetailId, NF_READ, true);
			ActionDone(pc_session_reply(&gSession, gDetailId, text), "R\xe9ponse envoy\xe9\x65", "R\xe9ponse gard\xe9\x65");
			return true;
		case DetailDismissBtn:
			StoreSetFlag(gDetailId, NF_ACTIVE, false);
			ActionDone(pc_session_dismiss(&gSession, gDetailId), "Effac\xe9\x65 sur le t\xe9l\xe9phone", "Effacement gard\xe9");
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
		h = StoreLock((UInt16)e->data.lstSelect.selection, &v);
		if (!h)
			return true;
		gDetailId = v.hdr->id;
		MemHandleUnlock(h);
		StoreSetFlag(gDetailId, NF_READ, true);
		FrmGotoForm(DetailForm);
		return true;
	case ctlSelectEvent:
		switch (e->data.ctlSelect.controlID) {
		case MainConnectBtn:
			if (gWantLink)
				UserDisconnect();
			else
				Connect();
			return true;
		case MainPhoneBtn:
			if (gWantLink)
				UserDisconnect();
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

	do {
		EvtGetEvent(&e, LoopTimeout());
		if (!SysHandleEvent(&e) && !MenuHandleEvent(NULL, &e, &err) && !AppHandleEvent(&e))
			FrmDispatchEvent(&e);
		if (gAutoConnect && FrmGetActiveFormID() == MainForm && e.eType == nilEvent) {
			gAutoConnect = false;
			Connect();
		}
		WatchLink();
		PumpLink();
		if (gLedOn && DisplayOn())
			MessageLed(false);
		if (gAsleepShown != gAsleepCount && DisplayOn()) {
			Char msg[48];
			gAsleepShown = gAsleepCount;
			StrPrintF(msg, "%u %s", gAsleepCount, gToneDiag);
			SetStatus(msg);
		}
		if (gDirty)
			RefreshList(true);
	} while (e.eType != appStopEvent);
}

static void RemSleepNotify(Boolean on)
{
	UInt16 card;
	LocalID db;

	SysCurAppDatabase(&card, &db);
	if (on)
		SysNotifyRegister(card, db, hsNotifyRemSleepRequestEvent, NULL, sysNotifyNormalPriority, NULL);
	else
		SysNotifyUnregister(card, db, hsNotifyRemSleepRequestEvent, sysNotifyNormalPriority);
}

UInt32 PilotMain(UInt16 cmd, MemPtr cmdPBP, UInt16 launchFlags)
{
	SysNotifyParamType *n;
	UInt32 version;

	if (cmd == sysAppLaunchCmdNotify && (launchFlags & sysAppLaunchFlagSubCall)) {
		/* Screen off with the link wanted: keep running (REM sleep) so a notification can buzz the Palm.
		 * CBA: the 50 ms loop keeps turning in REM sleep; measure the battery cost before tuning it. */
		n = (SysNotifyParamType *)cmdPBP;
		if (n->notifyType == hsNotifyRemSleepRequestEvent && gWantLink)
			((SleepEventParamType *)n->notifyDetailsP)->deferSleep++;
		return 0;
	}
	if (cmd == sysAppLaunchCmdAttention) {
		/* without globals (app not running) there is nothing to draw: its alerts were forgotten on exit */
		if (launchFlags & sysAppLaunchFlagSubCall)
			AttentionCommand((AttnLaunchCodeArgsType *)cmdPBP);
		return 0;
	}
	if (cmd != sysAppLaunchCmdNormalLaunch)
		return 0;
	LoadPrefs();
	pc_session_init(&gSession, &gSaved);
	if (StoreOpen() != errNone) {
		FrmCustomAlert(InfoAlert, "Impossible d'ouvrir l'historique.", "", "");
		return 0;
	}
	StrCopy(gStatus, gConfig.hasPhone ? "Hors ligne" : "Aucun t\xe9l\xe9phone choisi");
	if (gSaved.count)
		StrPrintF(gStatus + StrLen(gStatus), ", %u en attente", gSaved.count);
	gAutoConnect = gConfig.hasPhone;
	gRetryDelay = retryMin;
	FrmGotoForm(MainForm);
	gTreo = FtrGet(hsFtrCreator, hsFtrIDVersion, &version) == errNone;
	RemSleepNotify(true);
	AppEventLoop();
	RemSleepNotify(false);
	ForgetAllAlerts();
	MessageLed(false);
	LinkClose();
	FrmCloseAllForms();
	StoreClose();
	return 0;
}
