/* On-device protocol self-test: replays protocol/vectors.txt (embedded as resource 'vect' 1)
 * against core/proto.c on the real 68k runtime (16-bit int, big-endian), then shows a summary.
 * Mirrors test_proto.c without libc. Build: make selftest. */
#include <PalmOS.h>

#include "proto.h"

#define SelfTestAlert 3000

/* Statics, not locals: the Palm stack is only a few KB. */
static char line[PC_MAX_LINE + 1], copy[PC_MAX_LINE + 1], out[PC_MAX_LINE + 1];
static UInt16 checks, failed, first_bad;

typedef struct {
	const char *p;
	UInt16 len;
} tok_t;

static void result(Boolean ok, UInt16 lineno)
{
	checks++;
	if (!ok) {
		failed++;
		if (!first_bad)
			first_bad = lineno;
	}
}

static int hexval(char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	return -1;
}

/* Decodes a hex token ("-" = empty) into dst. Returns length, or -1. */
static Int16 unhex(tok_t t, char *dst, UInt16 cap)
{
	UInt16 i, n = 0;

	if (t.len == 1 && t.p[0] == '-')
		return 0;
	if (t.len % 2)
		return -1;
	for (i = 0; i < t.len; i += 2) {
		int hi = hexval(t.p[i]), lo = hexval(t.p[i + 1]);
		if (hi < 0 || lo < 0 || n >= cap)
			return -1;
		dst[n++] = (char)(hi * 16 + lo);
	}
	return (Int16)n;
}

static Boolean tok_is(tok_t t, const char *s)
{
	UInt16 i;
	for (i = 0; i < t.len; i++)
		if (s[i] != t.p[i])
			return false;
	return s[t.len] == '\0';
}

/* Decimal text of v (with '-' when neg) compared to token t. */
static Boolean dec_is(tok_t t, UInt32 v, Boolean neg)
{
	char buf[12];
	Int16 i = 11;

	buf[i] = '\0';
	do {
		buf[--i] = (char)('0' + v % 10);
		v /= 10;
	} while (v);
	if (neg)
		buf[--i] = '-';
	return tok_is(t, buf + i);
}

static void run_case(tok_t *tok, UInt16 ntok, UInt16 lineno)
{
	Int16 len, i;
	pc_msg msg;
	int r;

	if (tok_is(tok[0], "ok")) {
		Boolean ok;
		UInt16 nf = ntok - 2;
		len = unhex(tok[1], line, PC_MAX_LINE);
		if (len < 0 || nf > PC_MAX_FIELDS) {
			result(false, lineno);
			return;
		}
		MemMove(copy, line, len);
		r = pc_parse(copy, (UInt16)len, &msg);
		ok = r == PC_OK && msg.count == nf;
		for (i = 0; ok && i < (Int16)nf; i++) {
			Int16 fl = unhex(tok[2 + i], out, PC_MAX_LINE);
			out[fl < 0 ? 0 : fl] = '\0';
			ok = fl >= 0 && StrCompare(out, msg.field[i]) == 0 && (Int16)StrLen(msg.field[i]) == fl;
		}
		if (ok) /* format the parsed fields back: must give the original line */
			ok = pc_format((const char *const *)msg.field, msg.count, out, sizeof(out)) == (UInt16)len + 1
			     && MemCmp(out, line, len) == 0 && out[len] == '\n';
		result(ok, lineno);
	} else if (tok_is(tok[0], "err") && ntok == 3) {
		len = unhex(tok[1], line, PC_MAX_LINE + 1);
		if (len < 0) { /* the too_long cases exceed our buffer: check the length rule only */
			result(tok[1].len / 2 > PC_MAX_LINE - 1 && tok_is(tok[2], "too_long"), lineno);
			return;
		}
		r = pc_parse(line, (UInt16)len, &msg);
		result(tok_is(tok[2], pc_result_name(r)), lineno);
	} else if ((tok_is(tok[0], "uint") || tok_is(tok[0], "int")) && ntok == 3) {
		Boolean is_int = tok[0].p[0] == 'i', ok;
		UInt32 u;
		Int32 s;
		len = unhex(tok[1], out, 32);
		if (len < 0) {
			result(false, lineno);
			return;
		}
		out[len] = '\0';
		ok = is_int ? pc_parse_int(out, &s) : pc_parse_uint(out, &u);
		if (!ok)
			result(tok_is(tok[2], "bad"), lineno);
		else if (is_int)
			result(dec_is(tok[2], s < 0 ? (UInt32)0 - (UInt32)s : (UInt32)s, s < 0), lineno);
		else
			result(dec_is(tok[2], u, false), lineno);
	} else {
		result(false, lineno);
	}
}

static void run_vectors(const char *p, UInt32 size)
{
	const char *end = p + size;
	UInt16 lineno = 0, cases = 0;

	while (p < end) {
		tok_t tok[PC_MAX_FIELDS + 4];
		UInt16 ntok = 0;
		const char *eol = p;

		while (eol < end && *eol != '\n')
			eol++;
		lineno++;
		while (p < eol) {
			while (p < eol && *p == ' ')
				p++;
			if (p == eol)
				break;
			if (ntok < sizeof(tok) / sizeof(tok[0])) {
				tok[ntok].p = p;
				while (p < eol && *p != ' ')
					p++;
				tok[ntok].len = (UInt16)(p - tok[ntok].p);
				ntok++;
			} else {
				p = eol;
			}
		}
		p = eol + 1;
		if (ntok == 0 || tok[0].p[0] == '#')
			continue;
		cases++;
		run_case(tok, ntok, lineno);
	}
	result(cases > 50, 0);
}

UInt32 PilotMain(UInt16 cmd, MemPtr cmdPBP, UInt16 launchFlags)
{
	MemHandle h;
	char msg[64];

	if (cmd != sysAppLaunchCmdNormalLaunch)
		return 0;
	h = DmGetResource('vect', 1);
	if (!h) {
		FrmCustomAlert(SelfTestAlert, "vectors resource missing", "", "");
		return 0;
	}
	run_vectors((const char *)MemHandleLock(h), MemHandleSize(h));
	MemHandleUnlock(h);
	DmReleaseResource(h);
	if (failed)
		StrPrintF(msg, "FAIL: %u/%u checks failed, first at vectors.txt:%u", failed, checks, first_bad);
	else
		StrPrintF(msg, "PASS: %u checks", checks);
	FrmCustomAlert(SelfTestAlert, msg, "", "");
	return 0;
}
