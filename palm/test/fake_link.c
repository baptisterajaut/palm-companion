/* Stand-in for src/link.c in the emulator, which has no Bluetooth: one "phone" whose session replays
 * a canned state dump, cut in small reads, and acknowledges every action the Palm sends.
 * Matches test/notif_fixture.py: 105 updated, 104 absent from the dump, 103 deleted live, 200 and 201 new.
 * Build: make fake -> build/companion-fake.prc */
#include "link.h"

#define T "1796560000" /* 2026-12-06, phone clock */

static const Char script[] =
	"HELLO\t1\tFake phone\t0\n"
	"TIME\t" T "\t60\n"
	"NOTIF\t105\tSignal\tFamille\tMaman\t1796559900\tr\tTu viens dimanche ? On fait une raclette, apporte du vin "
	"s'il te pla\xeet. Et du fromage, ton p\xe8re a encore oubli\xe9.\n"
	"NOTIF\t103\tGmail\t\tLa Poste\t1796556000\t\tVotre colis est en route.\n"
	"NOTIF\t200\tSMS\t\tL\xe9o\t1796559990\tr\tTu as vu le match\\n hier ?\n"
	"STATE_END\n"
	"NOTIF\t201\tWhatsApp\tFoot du jeudi\tKarim\t1796559995\tr\tQui ram\xe8ne le ballon ?\n"
	"NOTIF_DEL\t103\n";

static Boolean open_;
static UInt16 pos;
static Char acks[256];
static UInt16 ackLen, ackPos;

UInt16 LinkTrusted(LinkPeer *peers, UInt16 max)
{
	if (!max)
		return 0;
	MemSet(&peers[0], sizeof(peers[0]), 0);
	StrCopy(peers[0].name, "Faux t\xe9l\xe9phone");
	return 1;
}

Err LinkDiscover(BtLibDeviceAddressType *addr)
{
	MemSet(addr, sizeof(*addr), 0);
	return errNone;
}

Err LinkOpen(const BtLibDeviceAddressType *addr)
{
	(void)addr;
	open_ = true;
	pos = 0;
	ackLen = ackPos = 0;
	return errNone;
}

void LinkClose(void)
{
	open_ = false;
}

void LinkLastError(Err *err, UInt16 *lineErrs)
{
	*err = 0;
	*lineErrs = 0;
}

Boolean LinkIsOpen(void)
{
	return open_;
}

Int32 LinkRead(void *buf, UInt32 cap)
{
	UInt32 n = 0;
	UInt8 *b = buf;

	if (!open_)
		return -1;
	if (pos == 0 || script[pos - 1] == '\n') /* acks only between script lines */
		while (n < cap && ackPos < ackLen)
			b[n++] = (UInt8)acks[ackPos++];
	while (n < cap && n < 7 && script[pos]) { /* small reads: lines arrive split */
		b[n++] = (UInt8)script[pos++];
		if (b[n - 1] == '\n')
			break;
	}
	return (Int32)n;
}

/* Acks "REPLY\t<seq>\t..." and "DISMISS\t<seq>\t...". */
Boolean LinkSend(const void *buf, UInt32 len)
{
	const Char *s = buf, *p;

	if (!open_)
		return false;
	if (StrNCompare(s, "REPLY\t", 6) && StrNCompare(s, "DISMISS\t", 8))
		return true;
	p = StrChr(s, '\t') + 1;
	if (ackLen + 32 > sizeof(acks))
		return true;
	StrCopy(acks + ackLen, "ACK\t");
	ackLen += 4;
	while (*p != '\t' && *p != '\n' && (UInt32)(p - s) < len)
		acks[ackLen++] = *p++;
	acks[ackLen++] = '\n';
	return true;
}
