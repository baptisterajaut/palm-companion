/* Background engine. See engine.h. No globals in this file: make a5check. */
#include <PalmOS.h>
#include <HsNavCommon.h> /* HsExt.h uses its types without including it */
#include <HsExt.h>
#include <TonesLibTypes.h> /* TonesLib.h needs it first, and the pre-OS 5 CharPtr type */
typedef Char *CharPtr;
#include <TonesLib.h>

#include "app.h"
#include "engine.h"
#include "resource.h"

#define unixToPalm 2082844800UL /* seconds from 1904-01-01 to 1970-01-01 */
#define ftrEngine 0             /* Feature (appCreator, ftrEngine): the running Engine */
#define popupNotify 'PaPp'      /* our own notification type, broadcast deferred to show the popup */
#define retryMin 15
#define retryMax 300 /* CBA: fixed backoff ceiling; tune once real battery numbers exist */
/* CBA: off while the engine is young: a crash in a callback would otherwise come back after every reset, with
 * the app protected and so not replaceable. Turn on once it has run clean for a while. */
#define restartOnReset 0

/* ---- saved state ---- */

static void SaveSession(Engine *e)
{
	/* only the used part of the queue */
	UInt16 size = (UInt16)((Char *)&e->saved.queue[e->saved.count] - (Char *)&e->saved);

	PrefSetAppPreferences(appCreator, prefSession, prefVersion, &e->saved, size, true);
}

void EngineSaveConfig(Engine *e)
{
	PrefSetAppPreferences(appCreator, prefConfig, prefVersion, &e->config, sizeof(e->config), true);
}

static void LoadPrefs(Engine *e)
{
	UInt16 size = sizeof(e->saved);

	if (PrefGetAppPreferences(appCreator, prefSession, &e->saved, &size, true) != prefVersion ||
	    e->saved.count > PC_QUEUE_MAX)
		MemSet(&e->saved, sizeof(e->saved), 0);
	size = sizeof(e->config);
	if (PrefGetAppPreferences(appCreator, prefConfig, &e->config, &size, true) != prefVersion)
		MemSet(&e->config, sizeof(e->config), 0);
}

/* ---- helpers ---- */

/* The app's history if it is running (one writer at a time), else opened for this call. */
static DmOpenRef OpenDb(Engine *e)
{
	return e->uiDb ? e->uiDb : StoreOpen();
}

static void CloseDb(Engine *e, DmOpenRef db)
{
	if (db && db != e->uiDb)
		DmCloseDatabase(db);
}

static void Changed(Engine *e)
{
	e->changes++;
	if (e->uiDb)
		EvtWakeup(); /* the app's EvtGetEvent returns and redraws */
}

Boolean EngineDisplayOn(Engine *e)
{
	UInt32 on = 1;

	if (e->treo)
		HsAttrGet(hsAttrDisplayOn, 0, &on); /* HsExtCommon.h:502 */
	return on != 0;
}

/* LED on as for a new SMS (HsExt.h:572). */
static void Led(Engine *e, Boolean on)
{
	UInt16 state = on ? kIndicatorAlertSMS : kIndicatorAlertNone;

	if (e->treo && on != e->ledOn)
		HsIndicatorState(kIndicatorCountForever, kIndicatorTypeLed, &state);
	e->ledOn = on;
}

/* The Treo's SMS tone with the user's SMS sound settings (TonesLib.h:183 and :109, TonesLibTypes.h:258-291),
 * vibrating per the ring switch position (HsExtCommon.h:503). */
static void PlayMessageTone(Engine *e)
{
	SoundPreference p;
	UInt32 ring = hsAttrRingSwitchLoud;
	Boolean loud;

	if (!e->tones || TonesLibGetSoundPrefs(e->tones, soundPrefTypeSMS, &p) || !p.tonePrefs.smsSoundPrefs.msgAlert)
		return;
	HsAttrGet(hsAttrRingSwitch, 0, &ring);
	loud = ring == hsAttrRingSwitchLoud;
	/* Silent: the tone at volume off still vibrates with the gentle SMS pattern; HsIndicatorState's vibrator uses
	 * the strong calendar pattern. Blocking, as RingTone.c:227: non-blocking was refused (0x9009 NotAllowed). */
	TonesLibPlayTone(e->tones, p.tonePrefs.smsSoundPrefs.messageTone, 1, loud ? p.soundOnVolume : toneVolumeOff,
	                 (loud ? p.soundOnVibrate : p.soundOffVibrate) ? toneVibrateSMS : toneVibrateNone, true);
}

/* Appends at most max bytes of src to dst (cap: dst size). */
static void Cat(Char *dst, const Char *src, UInt16 max, UInt16 cap)
{
	UInt16 n = StrLen(dst);

	while (*src && max-- && n < cap - 1)
		dst[n++] = *src++;
	dst[n] = 0;
}

/* ---- alerts ---- */

/* A live notification: screen off, the SMS tone and LED; Palm Companion in front, its list is enough (the LED
 * goes off when the screen comes back); another app in front, a popup over it, also screen off so that it waits
 * there when the screen comes back (no public call turns the display on: hsAttrDisplayOn is read-only).
 * Closing the popup turns the LED off. */
static void Alert(Engine *e, UInt32 id, const Char *app, const Char *conversation, const Char *sender,
                  const Char *body)
{
	SysNotifyParamType n;

	if (!EngineDisplayOn(e)) {
		e->asleep++;
		Led(e, true);
		PlayMessageTone(e);
	}
	if (e->uiDb)
		return;
	Led(e, true);
	e->popupId = id;
	e->popWho[0] = 0;
	if (*conversation && StrCompare(conversation, sender) != 0) {
		Cat(e->popWho, conversation, 30, sizeof(e->popWho));
		Cat(e->popWho, " / ", 3, sizeof(e->popWho));
	}
	Cat(e->popWho, *sender ? sender : app, 30, sizeof(e->popWho));
	e->popBody[0] = 0;
	Cat(e->popBody, body, sizeof(e->popBody) - 1, sizeof(e->popBody));
	if (e->popupOpen)
		return; /* shown when the open one closes */
	MemSet(&n, sizeof(n), 0);
	n.notifyType = popupNotify;
	n.broadcaster = appCreator;
	SysNotifyBroadcastDeferred(&n, 0); /* runs PopupEvent from the foreground app's event loop */
}

/* The popup, over whatever app is in front. Our resource database is not open there: open it so the alert
 * resource is found. "Voir" switches to Palm Companion on that notification. */
static Err PopupEvent(SysNotifyParamType *n)
{
	Engine *e = (Engine *)n->userDataP;
	DmOpenRef r;
	UInt32 shown;
	UInt16 button;

	if (e->popupOpen || e->uiDb || !e->popupId)
		return errNone;
	do {
		shown = e->popupId;
		e->popupOpen = true;
		r = DmOpenDatabase(e->card, e->db, dmModeReadOnly);
		button = FrmCustomAlert(NotifAlert, e->popWho, e->popBody, " ");
		if (r)
			DmCloseDatabase(r);
		e->popupOpen = false;
		if (button == 0) {
			e->openId = shown;
			e->popupId = 0;
			Led(e, false);
			SysUIAppSwitch(e->card, e->db, sysAppLaunchCmdNormalLaunch, NULL);
			return errNone;
		}
	} while (e->popupId != shown && !e->uiDb); /* another one came while it was open */
	e->popupId = 0;
	Led(e, false);
	return errNone;
}

/* Treo REM sleep: deferring the request keeps the code running with the screen off. */
static Err RemEvent(SysNotifyParamType *n)
{
	Engine *e = (Engine *)n->userDataP;

	if (e->running)
		((SleepEventParamType *)n->notifyDetailsP)->deferSleep++;
	return errNone;
}

/* ---- reconnects ---- */

static void RetryProc(UInt16 cmd, SysAlarmTriggeredParamType *p);

static void ScheduleRetry(Engine *e)
{
	AlmSetProcAlarm(RetryProc, (UInt32)e, TimGetSeconds() + e->retryDelay);
	e->retryDelay = e->retryDelay * 2 > retryMax ? retryMax : e->retryDelay * 2;
}

static void Connect(Engine *e)
{
	if (!e->link.libOpen && LinkOpenLib(&e->link) != errNone) {
		ScheduleRetry(e); /* Bluetooth not ready yet (just after a reset) */
		return;
	}
	LinkStart(&e->link, &e->config.phone);
	Changed(e);
}

static void RetryProc(UInt16 cmd, SysAlarmTriggeredParamType *p)
{
	Engine *e = (Engine *)p->ref;

	p->purgeAlarm = true;
	if (!e || !e->running)
		return;
	if (cmd == almProcCmdReschedule) /* the clock changed */
		AlmSetProcAlarm(RetryProc, (UInt32)e, TimGetSeconds() + e->retryDelay);
	else if (cmd == almProcCmdTriggered && (e->link.state == LINK_FAILED || e->link.state == LINK_IDLE))
		Connect(e);
}

/* ---- link hooks (link.h) ---- */

void LinkOpened(Link *l)
{
	Engine *e = (Engine *)l;

	e->retryDelay = retryMin;
	pc_lines_init(&e->lines);
	StoreDumpBegin(&e->seen);
	pc_session_start(&e->session, "Palm");
	Changed(e);
}

void LinkFailed(Link *l)
{
	Engine *e = (Engine *)l;

	pc_session_stop(&e->session);
	if (e->running)
		ScheduleRetry(e);
	Changed(e);
}

void LinkReceived(Link *l, const UInt8 *data, UInt16 len)
{
	Engine *e = (Engine *)l;
	UInt16 i;

	for (i = 0; i < len; i++)
		if (pc_lines_push(&e->lines, data[i]) == PC_LINE_READY)
			pc_session_line(&e->session, e->lines.buf, e->lines.len);
}

/* ---- session hooks (core/session.h) ---- */

void pc_host_send(void *host, const char *line, uint16_t len)
{
	LinkSend(&((Engine *)host)->link, line, len); /* false: the link is down and LinkFailed already ran */
}

void pc_host_close(void *host, const char *reason)
{
	Engine *e = host;

	(void)reason; /* CBA: only "incompatible protocol version"; shown as a link error */
	LinkStop(&e->link);
	e->link.state = LINK_FAILED;
	e->link.lastErr = 1;
	LinkFailed(&e->link);
}

void pc_host_time(void *host, uint32_t now, int32_t tz)
{
	Engine *e = host;
	UInt32 palm = now + unixToPalm + tz * 60, mine = TimGetSeconds();

	if (e->config.tzOffsetMin != tz) {
		e->config.tzOffsetMin = tz;
		EngineSaveConfig(e);
	}
	/* A SIM-less Treo has no network time: the phone's clock is the best one around. */
	if (palm > mine + 60 || mine > palm + 60)
		TimSetSeconds(palm);
}

void pc_host_hello(void *host, const char *device)
{
	Engine *e = host;

	if (StrCompare(e->config.phoneName, device) == 0)
		return;
	StrNCopy(e->config.phoneName, device, sizeof(e->config.phoneName) - 1);
	e->config.phoneName[sizeof(e->config.phoneName) - 1] = 0;
	EngineSaveConfig(e);
}

void pc_host_notif(void *host, uint32_t id, const char *app, const char *conversation, const char *sender,
                   uint32_t posted, uint8_t flags, uint32_t thread, const char *body)
{
	Engine *e = host;
	DmOpenRef db = OpenDb(e);
	Boolean fresh, mine = (flags & PC_NOTIF_MINE) != 0;

	if (!db)
		return;
	/* a notification arriving live (not the state dump) alerts, not our own messages.
	 * CBA: always on; per-app or quiet hours later */
	fresh = !mine && e->session.state == PC_SESSION_LIVE && StoreFind(db, id) == STORE_NONE;
	if (mine)
		StoreDropEcho(db, app, conversation, thread, body);
	StorePut(db, &e->seen, id, app, conversation, sender, posted,
	         (UInt8)(((flags & PC_NOTIF_REPLY) ? NF_REPLY : 0) | (mine ? NF_MINE : 0)), thread, body);
	CloseDb(e, db);
	Changed(e);
	if (fresh)
		Alert(e, id, app, conversation, sender, body);
}

void pc_host_notif_del(void *host, uint32_t id)
{
	Engine *e = host;
	DmOpenRef db = OpenDb(e);

	if (!db)
		return;
	StoreSetFlag(db, id, NF_ACTIVE, false);
	CloseDb(e, db);
	Changed(e);
}

void pc_host_dump_end(void *host)
{
	Engine *e = host;
	DmOpenRef db = OpenDb(e);

	if (!db)
		return;
	StoreDumpEnd(db, &e->seen);
	CloseDb(e, db);
	Changed(e);
}

void pc_host_call(void *host, const char *state, const char *name, const char *number)
{
	(void)host; (void)state; (void)name; (void)number; /* CBA: calls come in phase 5 */
}

void pc_host_acked(void *host, uint32_t seq)
{
	(void)seq;
	Changed((Engine *)host);
}

void pc_host_saved_changed(void *host)
{
	SaveSession((Engine *)host);
}

/* ---- lifecycle ---- */

static Boolean FindApp(UInt16 *card, LocalID *db)
{
	DmSearchStateType st;

	return DmGetNextDatabaseByTypeCreator(true, &st, sysFileTApplication, appCreator, true, card, db) == errNone;
}

/* Keeps the code resource locked once the app exits (callbacks point into it), and the database from being
 * deleted or overwritten under them. */
static void LockCode(Engine *e, Boolean lock)
{
	DmOpenRef r = DmOpenDatabase(e->card, e->db, dmModeReadOnly);
	MemHandle h;

	if (!r)
		return;
	h = DmGet1Resource('code', 1);
	if (h) {
		if (lock)
			MemHandleLock(h);
		else
			MemHandleUnlock(h);
		DmReleaseResource(h);
	}
	DmCloseDatabase(r);
	DmDatabaseProtect(e->card, e->db, lock);
}

Engine *EngineLoad(void)
{
	Engine *e;
	UInt32 p;

	if (FtrGet(appCreator, ftrEngine, &p) == errNone)
		return (Engine *)p;
	e = MemPtrNew(sizeof(Engine));
	if (!e)
		return NULL;
	MemSet(e, sizeof(Engine), 0);
	e->link.sdpSock = e->link.rfSock = -1;
	LoadPrefs(e);
	pc_session_init(&e->session, &e->saved, e);
	e->treo = FtrGet(hsFtrCreator, hsFtrIDVersion, &p) == errNone;
	FindApp(&e->card, &e->db);
	return e;
}

void EngineFree(Engine *e)
{
	if (e && !e->running)
		MemPtrFree(e);
}

Err EngineStart(Engine *e)
{
	if (e->running)
		return errNone;
	if (!e->config.hasPhone || !e->db)
		return dmErrCantFind;
	MemPtrSetOwner(e, 0); /* system-owned: survives the app */
	FtrSet(appCreator, ftrEngine, (UInt32)e);
	LockCode(e, true);
	if (e->treo && SysLibFind(tonesLibName, &e->tones) && SysLibLoad(tonesLibType, tonesLibCreator, &e->tones))
		e->tones = 0; /* like PalmOne/Samples/_RingTone (RingTone.c:405-410): no TonesLibOpen */
	SysNotifyRegister(e->card, e->db, hsNotifyRemSleepRequestEvent, RemEvent, sysNotifyNormalPriority, e);
	SysNotifyRegister(e->card, e->db, popupNotify, PopupEvent, sysNotifyNormalPriority, e);
	e->running = true;
	e->retryDelay = retryMin;
	if (!e->config.wantLink) {
		e->config.wantLink = 1;
		EngineSaveConfig(e);
	}
	Connect(e);
	return errNone;
}

void EngineStop(Engine *e)
{
	if (!e->running)
		return;
	e->running = false;
	AlmSetProcAlarm(RetryProc, 0, 0);
	SysNotifyUnregister(e->card, e->db, hsNotifyRemSleepRequestEvent, sysNotifyNormalPriority);
	SysNotifyUnregister(e->card, e->db, popupNotify, sysNotifyNormalPriority);
	LinkCloseLib(&e->link);
	pc_session_stop(&e->session);
	Led(e, false);
	FtrUnregister(appCreator, ftrEngine);
	LockCode(e, false);
	e->config.wantLink = 0;
	EngineSaveConfig(e);
	Changed(e);
}

void EngineReset(void)
{
	Engine *e;
	UInt16 card, i;
	LocalID db;

	/* CBA: whether the protect count survives a reset is unknown; clear it so the app can still be updated */
	if (FindApp(&card, &db))
		for (i = 0; i < 8 && DmDatabaseProtect(card, db, false) == errNone; i++)
			;
	if (!restartOnReset)
		return;
	e = EngineLoad();
	if (!e)
		return;
	if (e->config.wantLink && e->config.hasPhone && EngineStart(e) == errNone)
		return;
	EngineFree(e);
}

/* ---- app side ---- */

Boolean EngineReply(Engine *e, UInt32 id, const Char *text)
{
	return pc_session_reply(&e->session, id, text) != 0;
}

Boolean EngineDismiss(Engine *e, UInt32 id)
{
	return pc_session_dismiss(&e->session, id) != 0;
}

void EngineSeen(Engine *e)
{
	Led(e, false);
	e->asleep = 0;
}
