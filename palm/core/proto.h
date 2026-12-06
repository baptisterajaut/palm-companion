/* Palm Companion protocol v1: line parsing and formatting (see protocol/PROTOCOL.md).
 * Portable C89: built for the host tests and for the Palm (m68k, 16-bit int). */
#ifndef PROTO_H
#define PROTO_H

#include <stdint.h>

#define PC_MAX_LINE   1024 /* bytes on the wire, LF included */
#define PC_MAX_FIELDS 10

/* Parse results. Order matches the check order of the spec. */
enum {
	PC_OK = 0,
	PC_EMPTY,           /* keepalive: ignore silently */
	PC_TOO_LONG,
	PC_BAD_BYTE,
	PC_TOO_MANY_FIELDS,
	PC_BAD_ESCAPE,
	PC_BAD_TYPE,
	PC_ARITY
};

typedef struct {
	uint8_t count;                /* number of fields, type included */
	char *field[PC_MAX_FIELDS];   /* NUL-terminated, unescaped; field[0] is the type */
} pc_msg;

/* Parses one line (content only, no LF) in place: the buffer is unescaped and split, and
 * msg->field points into it. The buffer must hold len + 1 bytes (room for the last NUL). */
int pc_parse(char *line, uint16_t len, pc_msg *msg);

/* Writes fields as one escaped line, LF included. Returns the byte count, or 0 if the line
 * would exceed PC_MAX_LINE or cap, or count is 0 or above PC_MAX_FIELDS. */
uint16_t pc_format(const char *const *fields, uint8_t count, char *out, uint16_t cap);

/* Field value parsing per the spec. Return 1 on success, 0 on malformed or out of range. */
int pc_parse_uint(const char *s, uint32_t *out);
int pc_parse_int(const char *s, int32_t *out);

/* Name of a parse result, as written in vectors.txt ("ok", "too_long"...). */
const char *pc_result_name(int result);

/* Splits a byte stream into lines. Feed bytes one at a time. */
typedef struct {
	char buf[PC_MAX_LINE];   /* the line content, NUL-terminated when ready */
	uint16_t len;
	uint8_t overflow;        /* current line exceeded the limit, dropping until LF */
	uint8_t ready;           /* buf holds a line handed out by the last push */
} pc_lines;

enum {
	PC_LINE_NONE = 0,   /* need more bytes */
	PC_LINE_READY,      /* buf/len hold a complete line, valid until the next push */
	PC_LINE_DROPPED     /* an overlong line just ended and was discarded */
};

void pc_lines_init(pc_lines *l);
int pc_lines_push(pc_lines *l, uint8_t byte);

#endif
