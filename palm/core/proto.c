/* Palm Companion protocol v1 core. See proto.h and protocol/PROTOCOL.md.
 * No libc beyond <stdint.h>: Palm OS has no standard library. */
#include "proto.h"

/* Names inline, not pointers: a table of pointers is data reached through A5 on the Palm, and this code also
 * runs from system callbacks after the app has exited (src/engine.c). */
static const struct {
	char type[10];
	uint8_t count;
} arity[] = {
	{"HELLO", 4}, {"TIME", 3}, {"NOTIF", 9}, {"NOTIF_DEL", 2}, {"REPLY", 4},
	{"DISMISS", 3}, {"CALL", 4}, {"CALL_ACT", 3}, {"ACK", 2}, {"STATE_END", 1}
};

static int str_eq(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

int pc_parse(char *line, uint16_t len, pc_msg *msg)
{
	uint16_t i, w;
	uint8_t n, tabs = 0, too_many = 0;
	char *t;

	if (len == 0)
		return PC_EMPTY;
	if (len > PC_MAX_LINE - 1)
		return PC_TOO_LONG;
	for (i = 0; i < len; i++) {
		if (line[i] == '\0' || line[i] == '\r') /* raw CR: only \\r is canonical */
			return PC_BAD_BYTE;
		if (line[i] == '\t')
			tabs++;
		if (tabs > PC_MAX_FIELDS - 1) /* latch it: tabs wraps past 255 */
			too_many = 1;
	}
	if (too_many)
		return PC_TOO_MANY_FIELDS;

	/* Unescape and split in one pass; w never overtakes i, so it works in place. */
	msg->count = 1;
	msg->field[0] = line;
	for (i = 0, w = 0; i < len; i++) {
		char c = line[i];
		if (c == '\t') {
			line[w++] = '\0';
			msg->field[msg->count++] = line + w;
		} else if (c == '\\') {
			if (++i == len)
				return PC_BAD_ESCAPE;
			switch (line[i]) {
			case '\\': line[w++] = '\\'; break;
			case 't': line[w++] = '\t'; break;
			case 'n': line[w++] = '\n'; break;
			case 'r': line[w++] = '\r'; break;
			default: return PC_BAD_ESCAPE;
			}
		} else {
			line[w++] = c;
		}
	}
	line[w] = '\0';

	t = msg->field[0];
	if (*t == '\0')
		return PC_BAD_TYPE;
	for (; *t; t++)
		if (!((*t >= 'A' && *t <= 'Z') || *t == '_'))
			return PC_BAD_TYPE;

	for (n = 0; n < sizeof(arity) / sizeof(arity[0]); n++)
		if (str_eq(msg->field[0], arity[n].type))
			return msg->count == arity[n].count ? PC_OK : PC_ARITY;
	return PC_OK; /* unknown type: valid shape, the caller ignores it */
}

uint16_t pc_format(const char *const *fields, uint8_t count, char *out, uint16_t cap)
{
	uint16_t w = 0, room;
	uint8_t f;
	const char *s;

	if (count == 0 || count > PC_MAX_FIELDS || cap == 0)
		return 0;
	if (cap > PC_MAX_LINE)
		cap = PC_MAX_LINE;
	room = cap - 1; /* content bytes; the last one is kept for the LF */
	for (f = 0; f < count; f++) {
		if (f > 0) {
			if (w + 1 > room)
				return 0;
			out[w++] = '\t';
		}
		for (s = fields[f]; *s; s++) {
			char esc = 0;
			switch (*s) {
			case '\\': esc = '\\'; break;
			case '\t': esc = 't'; break;
			case '\n': esc = 'n'; break;
			case '\r': esc = 'r'; break;
			}
			if (w + (esc ? 2 : 1) > room)
				return 0;
			if (esc) {
				out[w++] = '\\';
				out[w++] = esc;
			} else {
				out[w++] = *s;
			}
		}
	}
	out[w++] = '\n';
	return w;
}

/* Digits only, no leading zero unless the whole number is "0", at most limit. */
static int parse_digits(const char *s, uint32_t limit, uint32_t *out)
{
	uint32_t v = 0;

	if (*s == '\0' || (s[0] == '0' && s[1] != '\0'))
		return 0;
	for (; *s; s++) {
		uint32_t d;
		if (*s < '0' || *s > '9')
			return 0;
		d = (uint32_t)(*s - '0');
		if (v > (limit - d) / 10)
			return 0;
		v = v * 10 + d;
	}
	*out = v;
	return 1;
}

int pc_parse_uint(const char *s, uint32_t *out)
{
	return parse_digits(s, 0xFFFFFFFFUL, out);
}

int pc_parse_int(const char *s, int32_t *out)
{
	uint32_t v;

	if (*s == '-') {
		if (s[1] == '0' || !parse_digits(s + 1, 0x80000000UL, &v))
			return 0;
		/* -2147483648 has no positive int32 counterpart: negate in unsigned space. */
		*out = (int32_t)(0UL - v);
		return 1;
	}
	if (!parse_digits(s, 0x7FFFFFFFUL, &v))
		return 0;
	*out = (int32_t)v;
	return 1;
}

const char *pc_result_name(int result)
{
	switch (result) { /* not a table of pointers: see arity */
	case PC_OK: return "ok";
	case PC_EMPTY: return "empty";
	case PC_TOO_LONG: return "too_long";
	case PC_BAD_BYTE: return "bad_byte";
	case PC_TOO_MANY_FIELDS: return "too_many_fields";
	case PC_BAD_ESCAPE: return "bad_escape";
	case PC_BAD_TYPE: return "bad_type";
	case PC_ARITY: return "arity";
	default: return "?";
	}
}

void pc_lines_init(pc_lines *l)
{
	l->len = 0;
	l->overflow = 0;
	l->ready = 0;
}

int pc_lines_push(pc_lines *l, uint8_t byte)
{
	if (l->ready) { /* the previous line was handed out: start a new one */
		l->len = 0;
		l->ready = 0;
	}
	if (byte == '\n') {
		if (l->overflow) {
			pc_lines_init(l);
			return PC_LINE_DROPPED;
		}
		l->buf[l->len] = '\0';
		l->ready = 1;
		return PC_LINE_READY;
	}
	if (l->overflow)
		return PC_LINE_NONE;
	if (l->len == PC_MAX_LINE - 1) {
		l->overflow = 1;
		return PC_LINE_NONE;
	}
	l->buf[l->len++] = (char)byte;
	return PC_LINE_NONE;
}
