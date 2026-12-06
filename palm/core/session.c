/* Palm side of a protocol v1 session. See session.h. */
#include "session.h"

/* Statics, not locals: the Palm stack is only a few KB. */
static char out[PC_MAX_LINE];

static int str_eq(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

/* Writes v in decimal into buf (11 bytes) and returns buf. */
static char *u32_str(uint32_t v, char *buf)
{
	char tmp[10];
	int n = 0, i = 0;

	do {
		tmp[n++] = (char)('0' + v % 10);
		v /= 10;
	} while (v);
	while (n)
		buf[i++] = tmp[--n];
	buf[i] = 0;
	return buf;
}

static void send_fields(const char *const *fields, uint8_t count)
{
	uint16_t len = pc_format(fields, count, out, sizeof(out));

	if (len)
		pc_host_send(out, len);
}

static void send_action(const pc_action *a)
{
	char seq[11], id[11];
	const char *f[4];

	f[1] = u32_str(a->seq, seq);
	switch (a->type) {
	case PC_ACT_REPLY:
		f[0] = "REPLY";
		f[2] = u32_str(a->id, id);
		f[3] = a->text;
		send_fields(f, 4);
		break;
	case PC_ACT_DISMISS:
		f[0] = "DISMISS";
		f[2] = u32_str(a->id, id);
		send_fields(f, 3);
		break;
	case PC_ACT_CALL:
		f[0] = "CALL_ACT";
		f[2] = a->text;
		send_fields(f, 3);
		break;
	}
}

static int add_action(pc_session *s, uint8_t type, uint32_t id, const char *text)
{
	pc_saved *sv = s->saved;
	pc_action *a;
	uint16_t n = 0;

	if (sv->count >= PC_QUEUE_MAX)
		return 0;
	a = &sv->queue[sv->count++];
	a->type = type;
	a->id = id;
	a->seq = sv->have_seq ? ++sv->last_seq : 0;
	while (text[n] && n < PC_REPLY_MAX) {
		a->text[n] = text[n];
		n++;
	}
	a->text[n] = 0;
	pc_host_saved_changed();
	if (s->state == PC_SESSION_LIVE && a->seq)
		send_action(a);
	return 1;
}

/* A Palm without a counter starts it from the phone's clock (PROTOCOL.md), then numbers what waited. */
static void got_time(pc_session *s, uint32_t now)
{
	pc_saved *sv = s->saved;
	uint8_t i;

	if (sv->have_seq)
		return;
	sv->have_seq = 1;
	sv->last_seq = now;
	for (i = 0; i < sv->count; i++)
		sv->queue[i].seq = ++sv->last_seq;
	pc_host_saved_changed();
}

static void got_ack(pc_session *s, uint32_t seq)
{
	pc_saved *sv = s->saved;
	uint8_t i, j = 0;

	for (i = 0; i < sv->count; i++)
		if (sv->queue[i].seq != seq)
			sv->queue[j++] = sv->queue[i];
	if (j == sv->count)
		return; /* already acked: a resend crossed the first ACK */
	sv->count = j;
	pc_host_acked(seq);
	pc_host_saved_changed();
}

void pc_session_init(pc_session *s, pc_saved *saved)
{
	s->saved = saved;
	s->state = PC_SESSION_OFF;
}

void pc_session_start(pc_session *s, const char *device)
{
	const char *f[4];

	s->state = PC_SESSION_HELLO;
	f[0] = "HELLO";
	f[1] = "1";
	f[2] = device;
	f[3] = "0";
	send_fields(f, 4);
}

void pc_session_stop(pc_session *s)
{
	s->state = PC_SESSION_OFF;
}

void pc_session_line(pc_session *s, char *line, uint16_t len)
{
	pc_msg m;
	const char *t;
	uint32_t u, u2;
	int32_t i;
	uint8_t n;

	if (s->state == PC_SESSION_OFF)
		return;
	/* CBA: malformed lines are dropped silently; a log view could show them. */
	if (pc_parse(line, len, &m) != PC_OK)
		return;
	t = m.field[0];
	if (s->state == PC_SESSION_HELLO) {
		if (!str_eq(t, "HELLO"))
			return;
		if (!pc_parse_uint(m.field[1], &u) || u != 1) {
			s->state = PC_SESSION_OFF;
			pc_host_close("Version du protocole incompatible");
			return;
		}
		s->state = PC_SESSION_DUMP;
		return;
	}
	if (str_eq(t, "TIME")) {
		if (pc_parse_uint(m.field[1], &u) && pc_parse_int(m.field[2], &i)) {
			pc_host_time(u, i);
			got_time(s, u);
		}
	} else if (str_eq(t, "NOTIF")) {
		if (pc_parse_uint(m.field[1], &u) && pc_parse_uint(m.field[5], &u2)) {
			uint8_t reply = 0;
			for (t = m.field[6]; *t; t++)
				if (*t == 'r')
					reply = 1;
			pc_host_notif(u, m.field[2], m.field[3], m.field[4], u2, reply, m.field[7]);
		}
	} else if (str_eq(t, "NOTIF_DEL")) {
		if (pc_parse_uint(m.field[1], &u))
			pc_host_notif_del(u);
	} else if (str_eq(t, "CALL")) {
		pc_host_call(m.field[1], m.field[2], m.field[3]);
	} else if (str_eq(t, "ACK")) {
		if (pc_parse_uint(m.field[1], &u))
			got_ack(s, u);
	} else if (str_eq(t, "STATE_END")) {
		if (s->state != PC_SESSION_DUMP)
			return;
		s->state = PC_SESSION_LIVE;
		pc_host_dump_end();
		for (n = 0; n < s->saved->count; n++)
			if (s->saved->queue[n].seq)
				send_action(&s->saved->queue[n]);
	}
	/* HELLO again, or Palm-to-phone types: ignored. */
}

int pc_session_reply(pc_session *s, uint32_t id, const char *text)
{
	return add_action(s, PC_ACT_REPLY, id, text);
}

int pc_session_dismiss(pc_session *s, uint32_t id)
{
	return add_action(s, PC_ACT_DISMISS, id, "");
}

int pc_session_call(pc_session *s, const char *action)
{
	return add_action(s, PC_ACT_CALL, 0, action);
}
