/* Palm side of a protocol v1 session (see protocol/PROTOCOL.md, "Session (SPP)").
 * Portable C89, no libc: the app (src/) and the host tests (test/) provide the pc_host_* hooks. */
#ifndef SESSION_H
#define SESSION_H

#include "proto.h"

#define PC_QUEUE_MAX 50   /* CBA: actions waiting for an ACK (~15 KB); the UI refuses more until the phone is back */
#define PC_REPLY_MAX 300  /* reply bytes (cp1252); escaped, the REPLY line stays under PC_MAX_LINE */

enum { PC_ACT_REPLY = 1, PC_ACT_DISMISS, PC_ACT_CALL };

typedef struct {
	uint8_t type;                  /* PC_ACT_* */
	uint32_t seq;                  /* 0: not numbered yet (no counter and no TIME so far) */
	uint32_t id;                   /* notification id (REPLY, DISMISS) */
	char text[PC_REPLY_MAX + 1];   /* reply body or call action, NUL-terminated */
} pc_action;

/* Everything that must survive app launches: the app saves it whole after pc_host_saved_changed(). */
typedef struct {
	uint32_t last_seq;             /* last seq handed out */
	uint8_t have_seq;              /* 0 after a reinstall: last_seq restarts from the phone's TIME */
	uint8_t count;
	pc_action queue[PC_QUEUE_MAX]; /* oldest first */
} pc_saved;

enum { PC_SESSION_OFF = 0, PC_SESSION_HELLO, PC_SESSION_DUMP, PC_SESSION_LIVE };

/* No globals in here: the Palm runs it from system callbacks after the app has exited (src/engine.c). */
typedef struct {
	pc_saved *saved;
	void *host;                    /* handed back to every hook */
	uint8_t state;
	char out[PC_MAX_LINE];         /* line being sent */
} pc_session;

/* Once, with the saved state loaded (or zeroed on first launch). */
void pc_session_init(pc_session *s, pc_saved *saved, void *host);
/* Link up: sends HELLO and waits for the phone's. */
void pc_session_start(pc_session *s, const char *device);
/* One received line (content, no LF; modified in place, needs len + 1 bytes). */
void pc_session_line(pc_session *s, char *line, uint16_t len);
/* Link down. The queue is kept for the next session. */
void pc_session_stop(pc_session *s);

/* Queue an action, sent now if the session is live. Return 1, or 0 if the queue is full.
 * REPLY text longer than PC_REPLY_MAX is cut. */
int pc_session_reply(pc_session *s, uint32_t id, const char *text);
int pc_session_dismiss(pc_session *s, uint32_t id);
int pc_session_call(pc_session *s, const char *action);

/* Hooks, implemented by the app or the tests; host is the pointer given to pc_session_init.
 * Strings are only valid during the call. */
void pc_host_send(void *host, const char *line, uint16_t len);
void pc_host_close(void *host, const char *reason);            /* protocol error: drop the link */
void pc_host_time(void *host, uint32_t now, int32_t tz_offset_min);
/* The phone's HELLO: its device name. */
void pc_host_hello(void *host, const char *device);
enum { PC_NOTIF_REPLY = 1, PC_NOTIF_MINE = 2 }; /* NOTIF flags "r" and "m" */
/* thread: the conversation's stable id from the phone, 0 if none. */
void pc_host_notif(void *host, uint32_t id, const char *app, const char *conversation, const char *sender,
                   uint32_t posted, uint8_t flags, uint32_t thread, const char *body);
void pc_host_notif_del(void *host, uint32_t id);
/* State dump over: every notification not received since pc_session_start is no longer active. */
void pc_host_dump_end(void *host);
void pc_host_call(void *host, const char *state, const char *name, const char *number);
void pc_host_acked(void *host, uint32_t seq);
void pc_host_saved_changed(void *host);

#endif
