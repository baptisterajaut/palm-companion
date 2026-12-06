/* Host tests for core/session.c: the hooks record a transcript, each test checks it. */
#include <stdio.h>
#include <string.h>

#include "check.h"
#include "session.h"

static char log_[8192];
static int saves;

static void rec(const char *s)
{
	strcat(log_, s);
	strcat(log_, "\n");
}

void pc_host_send(void *host, const char *line, uint16_t len)
{
	char b[PC_MAX_LINE + 8];
	CHECK(host != NULL);
	sprintf(b, "> %.*s", (int)len - 1, line); /* without the LF */
	CHECK(line[len - 1] == '\n');
	rec(b);
}

void pc_host_close(void *host, const char *reason)
{
	char b[128];
	sprintf(b, "close %s", reason);
	CHECK(host != NULL);
	rec(b);
}

void pc_host_time(void *host, uint32_t now, int32_t tz)
{
	char b[64];
	sprintf(b, "time %lu %ld", (unsigned long)now, (long)tz);
	CHECK(host != NULL);
	rec(b);
}

void pc_host_notif(void *host, uint32_t id, const char *app, const char *conv, const char *sender, uint32_t posted,
                   uint8_t flags, uint32_t thread, const char *body)
{
	char b[2048];
	sprintf(b, "notif %lu %s|%s|%s|%lu|%d|%lu|%s", (unsigned long)id, app, conv, sender, (unsigned long)posted,
	        flags, (unsigned long)thread, body);
	CHECK(host != NULL);
	rec(b);
}

void pc_host_hello(void *host, const char *device)
{
	char b[128];
	sprintf(b, "hello %s", device);
	CHECK(host != NULL);
	rec(b);
}

void pc_host_notif_del(void *host, uint32_t id)
{
	char b[32];
	sprintf(b, "del %lu", (unsigned long)id);
	CHECK(host != NULL);
	rec(b);
}

void pc_host_dump_end(void *host)
{
	CHECK(host != NULL);
	rec("dump_end");
}

void pc_host_call(void *host, const char *state, const char *name, const char *number)
{
	char b[256];
	sprintf(b, "call %s|%s|%s", state, name, number);
	CHECK(host != NULL);
	rec(b);
}

void pc_host_acked(void *host, uint32_t seq)
{
	char b[32];
	sprintf(b, "acked %lu", (unsigned long)seq);
	CHECK(host != NULL);
	rec(b);
}

void pc_host_saved_changed(void *host)
{
	CHECK(host != NULL);
	saves++;
}

/* Feeds one line the way the app does: a writable copy with room for the NUL. */
static void feed(pc_session *s, const char *line)
{
	char b[PC_MAX_LINE + 1];
	strcpy(b, line);
	pc_session_line(s, b, (uint16_t)strlen(b));
}

static void reset(void)
{
	log_[0] = 0;
	saves = 0;
}

static void test_handshake_and_dump(void)
{
	pc_session s;
	pc_saved sv;

	memset(&sv, 0, sizeof(sv));
	pc_session_init(&s, &sv, &s);
	reset();
	pc_session_start(&s, "Treo 650");
	feed(&s, "NOTIF\t1\tA\t\tB\t5\t\t0\tearly"); /* before the phone's HELLO: ignored */
	feed(&s, "HELLO\t2\tAndroid\t0");
	feed(&s, "TIME\t1700000000\t60");
	feed(&s, "NOTIF\t7\tSignal\tFamille\tMaman\t1699999999\tr\t4000000000\tCoucou\\tça va ?");
	feed(&s, "NOTIF\t8\tMail\t\tBob\t1699999000\tx\t0\tHi");
	feed(&s, "NOTIF\t9\tMail\t\tBob\t1699999000\t\tnope\tHi"); /* bad thread: dropped */
	feed(&s, "STATE_END");
	feed(&s, "NOTIF_DEL\t8");
	feed(&s, "CALL\tring\tMaman\t0600");
	feed(&s, "garbage\there");
	CHECK(strcmp(log_,
	             "> HELLO\t2\tTreo 650\t0\n" "hello Android\n"
	             "time 1700000000 60\n"
	             "notif 7 Signal|Famille|Maman|1699999999|1|4000000000|Coucou\tça va ?\n"
	             "notif 8 Mail||Bob|1699999000|0|0|Hi\n"
	             "dump_end\n"
	             "del 8\n"
	             "call ring|Maman|0600\n") == 0);
	/* a first TIME starts the counter from the phone's clock */
	CHECK(sv.have_seq && sv.last_seq == 1700000000UL);
}

static void test_bad_version(void)
{
	pc_session s;
	pc_saved sv;

	memset(&sv, 0, sizeof(sv));
	pc_session_init(&s, &sv, &s);
	reset();
	pc_session_start(&s, "T");
	feed(&s, "HELLO\t1\tAndroid\t0");
	feed(&s, "TIME\t5\t0");
	CHECK(strcmp(log_, "> HELLO\t2\tT\t0\nclose Version du protocole incompatible\n") == 0);
	CHECK(s.state == PC_SESSION_OFF);
}

static void test_actions_queue_and_resend(void)
{
	pc_session s;
	pc_saved sv;
	int i;

	memset(&sv, 0, sizeof(sv));
	pc_session_init(&s, &sv, &s);
	reset();
	/* offline, no counter yet: the action waits unnumbered */
	CHECK(pc_session_reply(&s, 7, "Oui\tbien"));
	CHECK(sv.count == 1 && sv.queue[0].seq == 0);
	pc_session_start(&s, "T");
	feed(&s, "HELLO\t2\tAndroid\t0");
	feed(&s, "TIME\t1000\t0");
	CHECK(sv.queue[0].seq == 1001);
	CHECK(pc_session_dismiss(&s, 9)); /* during the dump: queued, sent with the rest at STATE_END */
	reset();
	feed(&s, "STATE_END");
	CHECK(strcmp(log_, "dump_end\n> REPLY\t1001\t7\tOui\\tbien\n> DISMISS\t1002\t9\n") == 0);
	reset();
	CHECK(pc_session_call(&s, "answer")); /* live: sent at once */
	CHECK(strcmp(log_, "> CALL_ACT\t1003\tanswer\n") == 0);
	reset();
	feed(&s, "ACK\t1002");
	feed(&s, "ACK\t1002"); /* duplicate: nothing more */
	CHECK(strcmp(log_, "acked 1002\n") == 0);
	CHECK(sv.count == 2 && sv.queue[0].seq == 1001 && sv.queue[1].seq == 1003);

	/* link drops; the next session resends what is still unacked, numbers unchanged */
	pc_session_stop(&s);
	CHECK(pc_session_reply(&s, 7, "encore") && sv.queue[2].seq == 1004);
	reset();
	pc_session_start(&s, "T");
	feed(&s, "HELLO\t2\tAndroid\t0");
	feed(&s, "TIME\t99\t0"); /* counter kept: a later TIME does not move it */
	feed(&s, "STATE_END");
	CHECK(strcmp(log_,
	             "> HELLO\t2\tT\t0\nhello Android\ntime 99 0\ndump_end\n"
	             "> REPLY\t1001\t7\tOui\\tbien\n> CALL_ACT\t1003\tanswer\n> REPLY\t1004\t7\tencore\n") == 0);

	/* queue full: refused */
	for (i = sv.count; i < PC_QUEUE_MAX; i++)
		CHECK(pc_session_dismiss(&s, (uint32_t)i));
	CHECK(!pc_session_dismiss(&s, 99));
	CHECK(sv.count == PC_QUEUE_MAX);
}

static void test_reply_cut(void)
{
	pc_session s;
	pc_saved sv;
	char big[PC_REPLY_MAX + 50];

	memset(&sv, 0, sizeof(sv));
	pc_session_init(&s, &sv, &s);
	memset(big, '\\', sizeof(big) - 1); /* worst case: every byte escaped */
	big[sizeof(big) - 1] = 0;
	pc_session_start(&s, "T");
	feed(&s, "HELLO\t2\tAndroid\t0");
	feed(&s, "TIME\t4000000000\t0");
	feed(&s, "STATE_END");
	reset();
	CHECK(pc_session_reply(&s, 4294967295UL, big));
	CHECK(strlen(sv.queue[0].text) == PC_REPLY_MAX);
	CHECK(strncmp(log_, "> REPLY\t4000000001\t4294967295\t\\\\", 32) == 0);
	CHECK(strlen(log_) == strlen("> REPLY\t4000000001\t4294967295\t\n") + 2 * PC_REPLY_MAX);
}

void test_session(void)
{
	test_handshake_and_dump();
	test_bad_version();
	test_actions_queue_and_resend();
	test_reply_cut();
}
