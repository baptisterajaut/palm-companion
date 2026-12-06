/* Background engine: the link to the phone, the protocol session, the notification history and the alerts,
 * run from system callbacks so they keep working once the app has exited (another app in front, or the Treo
 * screen off).
 *
 * Running: the state lives in a system-owned chunk found through a Feature; the code resource stays locked and
 * the app database protected (it cannot be overwritten: stop the engine before installing a new build).
 * Callbacks: BtLib (link.c); the Treo REM sleep request, deferred so the code keeps running screen off
 * (HsCreators.h:472-484); a deferred broadcast that shows the popup from the foreground app's event loop; a
 * procedure alarm that reconnects (AlarmMgr.h:112).
 * Offline: the app keeps its own Engine, registered nowhere, so replies queue up for the next connection.
 *
 * Engine code touches no globals: prc-tools reaches them through A5, which belongs to another app when a
 * callback runs (make a5check verifies the objects). Big buffers live in Engine, not on the foreign stack.
 * Measured on the Treo 650 with test/bgexp.c (2026-12-06). */
#ifndef ENGINE_H
#define ENGINE_H

#include <PalmOS.h>
#include "link.h"
#include "session.h"
#include "store.h"

typedef struct {
	BtLibDeviceAddressType phone;
	UInt8 hasPhone;
	UInt8 wantLink;    /* the user wants the link: the engine restarts after a reset */
	Int32 tzOffsetMin; /* last offset the phone gave, for showing times */
	Char phoneName[32]; /* as the phone gives it in HELLO; added at the end, older prefs read it as empty */
} AppConfig;

typedef struct {
	Link link;              /* first: the link hooks get a Link * and cast it back */
	pc_session session;
	pc_lines lines;
	pc_saved saved;
	AppConfig config;
	StoreSeen seen;
	Boolean running;
	Boolean treo;           /* HsExt present (HsExtCommon.h:189) */
	Boolean popupOpen;
	Boolean ledOn;
	UInt16 card;            /* the app's database */
	LocalID db;
	DmOpenRef uiDb;         /* the history as the app has it open; NULL while the app is not running */
	UInt16 tones;           /* Tones Library refNum, 0 if missing */
	UInt16 retryDelay;      /* seconds */
	UInt32 changes;         /* bumped when the history or the link changes: the app redraws */
	UInt16 asleep;          /* live notifications received screen off since the user last looked */
	UInt16 pad;
	UInt32 popupId;         /* notification shown by the popup */
	UInt32 openId;          /* popup "Voir": the app opens this notification at launch, then zeroes it */
	Char popWho[64];
	Char popBody[160];
} Engine;

/* The running engine, or a new offline one loaded from the saved state (free it with EngineFree). */
Engine *EngineLoad(void);
/* Offline engines only. */
void EngineFree(Engine *e);
/* Connects and keeps running in the background. The phone must be chosen (config.hasPhone). */
Err EngineStart(Engine *e);
/* Back offline: link closed, callbacks gone, code unlocked. */
void EngineStop(Engine *e);
/* sysAppLaunchCmdSystemReset: restarts the engine if the user wanted the link. No globals. */
void EngineReset(void);

/* Queue an action for the phone (sent now if connected). False if the queue is full. */
Boolean EngineReply(Engine *e, UInt32 id, const Char *text);
Boolean EngineDismiss(Engine *e, UInt32 id);
/* The user is looking: LED off, screen-off count reset. */
void EngineSeen(Engine *e);
Boolean EngineDisplayOn(Engine *e);
void EngineSaveConfig(Engine *e);

#endif
