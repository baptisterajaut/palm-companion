/* Protocol core tests: shared vectors (protocol/vectors.txt) plus line-splitter cases. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "proto.h"

#define VEC_LINE 8192

/* Decodes hex token into out ("-" = empty). Returns byte count, or -1 on bad hex. */
static int unhex(const char *tok, char *out, int cap)
{
	int n = 0;

	if (strcmp(tok, "-") == 0)
		return 0;
	while (tok[0] && tok[1] && n < cap) {
		unsigned int b;
		if (sscanf(tok, "%2x", &b) != 1)
			return -1;
		out[n++] = (char)b;
		tok += 2;
	}
	return *tok ? -1 : n;
}

static void vector_ok(int lineno, char **tok, int ntok)
{
	char line[PC_MAX_LINE + 1], copy[PC_MAX_LINE + 1], out[PC_MAX_LINE + 1];
	char want[PC_MAX_FIELDS][PC_MAX_LINE + 1];
	const char *fields[PC_MAX_FIELDS];
	pc_msg msg;
	int len, i, r, nf = ntok - 2;
	uint16_t olen;

	len = unhex(tok[1], line, PC_MAX_LINE);
	CHECK(len >= 0 && nf <= PC_MAX_FIELDS);
	if (len < 0 || nf > PC_MAX_FIELDS)
		return;
	for (i = 0; i < nf; i++) {
		int fl = unhex(tok[2 + i], want[i], PC_MAX_LINE);
		CHECK(fl >= 0);
		want[i][fl < 0 ? 0 : fl] = '\0';
		fields[i] = want[i];
	}
	memcpy(copy, line, (size_t)len);
	r = pc_parse(copy, (uint16_t)len, &msg);
	if (r != PC_OK || msg.count != nf) {
		fprintf(stderr, "vectors.txt:%d: parse gave %s with %d fields, want ok with %d\n",
			lineno, pc_result_name(r), r == PC_OK ? msg.count : 0, nf);
		CHECK(0);
		return;
	}
	for (i = 0; i < nf; i++) {
		if (strcmp(msg.field[i], want[i]) != 0) {
			fprintf(stderr, "vectors.txt:%d: field %d differs\n", lineno, i);
			CHECK(0);
		}
	}
	olen = pc_format(fields, (uint8_t)nf, out, sizeof(out));
	if (olen != len + 1 || memcmp(out, line, (size_t)len) != 0 || out[len] != '\n') {
		fprintf(stderr, "vectors.txt:%d: format does not give the line back\n", lineno);
		CHECK(0);
	}
	CHECK(1);
}

static void vector_err(int lineno, char **tok)
{
	char line[VEC_LINE];
	pc_msg msg;
	int len = unhex(tok[1], line, VEC_LINE - 1), r;

	CHECK(len >= 0);
	if (len < 0)
		return;
	r = pc_parse(line, (uint16_t)len, &msg);
	if (strcmp(pc_result_name(r), tok[2]) != 0) {
		fprintf(stderr, "vectors.txt:%d: parse gave %s, want %s\n", lineno, pc_result_name(r), tok[2]);
		CHECK(0);
		return;
	}
	CHECK(1);
}

static void vector_num(int lineno, char **tok, int is_int)
{
	char text[64];
	int len = unhex(tok[1], text, sizeof(text) - 1), ok;
	uint32_t u = 0;
	int32_t s = 0;
	int want_ok = strcmp(tok[2], "bad") != 0;

	CHECK(len >= 0);
	if (len < 0)
		return;
	text[len] = '\0';
	ok = is_int ? pc_parse_int(text, &s) : pc_parse_uint(text, &u);
	if (ok != want_ok
	    || (ok && is_int && s != (int32_t)strtol(tok[2], NULL, 10))
	    || (ok && !is_int && u != (uint32_t)strtoul(tok[2], NULL, 10))) {
		fprintf(stderr, "vectors.txt:%d: %s(\"%s\") wrong\n", lineno, tok[0], text);
		CHECK(0);
		return;
	}
	CHECK(1);
}

static void test_vectors(const char *path)
{
	static char buf[VEC_LINE];
	FILE *f = fopen(path, "r");
	int lineno = 0, cases = 0;

	CHECK(f != NULL);
	if (!f) {
		fprintf(stderr, "cannot open %s\n", path);
		return;
	}
	while (fgets(buf, sizeof(buf), f)) {
		char *tok[PC_MAX_FIELDS + 4];
		int ntok = 0;
		char *p = strtok(buf, " \n");

		lineno++;
		while (p && ntok < (int)(sizeof(tok) / sizeof(tok[0]))) {
			tok[ntok++] = p;
			p = strtok(NULL, " \n");
		}
		if (ntok == 0 || tok[0][0] == '#')
			continue;
		cases++;
		if (strcmp(tok[0], "ok") == 0 && ntok >= 3)
			vector_ok(lineno, tok, ntok);
		else if (strcmp(tok[0], "err") == 0 && ntok == 3)
			vector_err(lineno, tok);
		else if ((strcmp(tok[0], "uint") == 0 || strcmp(tok[0], "int") == 0) && ntok == 3)
			vector_num(lineno, tok, tok[0][0] == 'i');
		else {
			fprintf(stderr, "vectors.txt:%d: unknown case\n", lineno);
			CHECK(0);
		}
	}
	fclose(f);
	CHECK(cases > 50); /* guards against reading an empty or truncated file */
}

static int push_str(pc_lines *l, const char *s, int *ready, int *dropped)
{
	int r = PC_LINE_NONE;
	for (; *s; s++) {
		r = pc_lines_push(l, (uint8_t)*s);
		if (r == PC_LINE_READY)
			(*ready)++;
		if (r == PC_LINE_DROPPED)
			(*dropped)++;
	}
	return r;
}

static void test_lines(void)
{
	static pc_lines l;
	static char big[PC_MAX_LINE + 10];
	int ready = 0, dropped = 0;

	pc_lines_init(&l);
	CHECK(push_str(&l, "ACK\t1\n", &ready, &dropped) == PC_LINE_READY);
	CHECK(l.len == 5 && strcmp(l.buf, "ACK\t1") == 0);
	CHECK(push_str(&l, "AC", &ready, &dropped) == PC_LINE_NONE);
	CHECK(push_str(&l, "K\t2\n", &ready, &dropped) == PC_LINE_READY);
	CHECK(strcmp(l.buf, "ACK\t2") == 0);
	CHECK(push_str(&l, "\n", &ready, &dropped) == PC_LINE_READY && l.len == 0); /* keepalive */

	/* longest line passes, one byte more is dropped, and the next line is intact */
	memset(big, 'a', PC_MAX_LINE - 1);
	big[PC_MAX_LINE - 1] = '\n';
	big[PC_MAX_LINE] = '\0';
	CHECK(push_str(&l, big, &ready, &dropped) == PC_LINE_READY && l.len == PC_MAX_LINE - 1);
	memset(big, 'a', PC_MAX_LINE);
	big[PC_MAX_LINE] = '\n';
	big[PC_MAX_LINE + 1] = '\0';
	CHECK(push_str(&l, big, &ready, &dropped) == PC_LINE_DROPPED);
	CHECK(push_str(&l, "ACK\t3\n", &ready, &dropped) == PC_LINE_READY);
	CHECK(strcmp(l.buf, "ACK\t3") == 0);
	CHECK(ready == 5 && dropped == 1);
}

static void test_format_limits(void)
{
	static char body[PC_MAX_LINE + 1], out[PC_MAX_LINE + 1];
	const char *f[4];

	f[0] = "REPLY"; f[1] = "1"; f[2] = "2"; f[3] = body;
	memset(body, 'a', 1013);
	body[1013] = '\0';
	CHECK(pc_format(f, 4, out, sizeof(out)) == PC_MAX_LINE);     /* exactly fits */
	body[1013] = 'a';
	body[1014] = '\0';
	CHECK(pc_format(f, 4, out, sizeof(out)) == 0);               /* one byte over */
	CHECK(pc_format(f, 2, out, 6) == 0);                         /* "REPLY\t1\n" > cap */
	CHECK(pc_format(f, 1, out, 6) == 6);                         /* "REPLY\n" fits */
	CHECK(pc_format(f, 0, out, sizeof(out)) == 0);
	CHECK(pc_format(f, 9, out, sizeof(out)) == 0);
}

void test_proto(const char *vectors)
{
	test_vectors(vectors);
	test_lines();
	test_format_limits();
}
