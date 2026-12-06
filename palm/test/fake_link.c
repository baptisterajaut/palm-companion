/* Stand-in for src/link.c in the emulator, which has no Bluetooth: one "phone" whose session replays
 * a canned state dump, cut in small reads, and acknowledges every action the Palm sends.
 * The app's event loop drives it through LinkPoll (the real link is driven by BtLib callbacks). Globals are
 * fine here, it only runs while the app is in front; the script position is kept in a Feature, as the engine
 * stays connected across launches while globals start over.
 * Matches test/notif_fixture.py: 105 updated, 104 absent from the dump, 103 deleted live, 200, 201 and 202
 * new (202 joins the Famille thread of 104 and 105, 203 is the owner's own message there).
 * Build: make fake -> build/companion-fake-en.prc and -fr.prc */
#include "link.h" /* PalmOS.h first: app.h's prefVersion would clash with Preferences.h */
#include "app.h"

#define T "1796560000" /* 2026-12-06, phone clock */

/* The demo data follows the build language (README screenshots come from the English build). */
static const Char script[] =
	"HELLO\t2\tFake phone\t0\n"
	"TIME\t" T "\t60\n"
	TR("NOTIF\t105\tSignal\tFamily\tMom\t1796559900\tr\t77\tComing on Sunday? We're doing a barbecue, bring some wine "
	   "please. And cheese, your dad forgot it again.\n",
	   "NOTIF\t105\tSignal\tFamille\tMaman\t1796559900\tr\t77\tTu viens dimanche ? On fait une raclette, apporte du vin "
	   "s'il te pla\xeet. Et du fromage, ton p\xe8re a encore oubli\xe9.\n")
	TR("NOTIF\t103\tGmail\t\tParcel service\t1796556000\t\t0\tYour parcel is on its way.\n",
	   "NOTIF\t103\tGmail\t\tLa Poste\t1796556000\t\t0\tVotre colis est en route.\n")
	TR("NOTIF\t200\tSMS\t\tLeo\t1796559990\tr\t0\tDid you see the game\\n last night?\n",
	   "NOTIF\t200\tSMS\t\tL\xe9o\t1796559990\tr\t0\tTu as vu le match\\n hier ?\n")
	"STATE_END\n"
	TR("NOTIF\t201\tWhatsApp\tThursday football\tKarim\t1796559995\tr\t88\tWho's bringing the ball?\n",
	   "NOTIF\t201\tWhatsApp\tFoot du jeudi\tKarim\t1796559995\tr\t88\tQui ram\xe8ne le ballon ?\n")
	TR("NOTIF\t202\tSignal\tFamily\tDad\t1796559998\tr\t77\tI'll bring the bread.\n",
	   "NOTIF\t202\tSignal\tFamille\tPapa\t1796559998\tr\t77\tJe ram\xe8ne le pain.\n")
	TR("NOTIF\t203\tSignal\tFamily\tAlex\t1796559999\tm\t77\tGreat, I'll be there around noon with the cheese.\n",
	   "NOTIF\t203\tSignal\tFamille\tAlex\t1796559999\tm\t77\tParfait, j'arrive vers midi avec le fromage.\n")
	/* same conversation (thread 77) under another title: stays in the family thread */
	TR("NOTIF\t204\tSignal\tDad quoted you\tDad\t1796560000\tr\t77\tYes, come!\n",
	   "NOTIF\t204\tSignal\tPapa vous a cit\xe9\tPapa\t1796560000\tr\t77\tOui viens !\n")
	"NOTIF_DEL\t103\n";

#define ftrFakePos 1 /* Feature (appCreator, 1): script position */

static UInt16 pos;
static Char acks[256];
static UInt16 ackLen, ackPos;

UInt16 LinkTrusted(LinkPeer *peers, UInt16 max)
{
	if (!max)
		return 0;
	MemSet(&peers[0], sizeof(peers[0]), 0);
	StrCopy(peers[0].name, TR("Fake phone", "Faux t\xe9l\xe9phone"));
	return 1;
}

Err LinkDiscover(BtLibDeviceAddressType *addr)
{
	MemSet(addr, sizeof(*addr), 0);
	return errNone;
}

Err LinkOpenLib(Link *l)
{
	l->libOpen = true;
	l->state = LINK_IDLE;
	return errNone;
}

void LinkCloseLib(Link *l)
{
	LinkStop(l);
	l->libOpen = false;
}

void LinkStart(Link *l, const BtLibDeviceAddressType *addr)
{
	l->peer = *addr;
	l->state = LINK_CONNECTING; /* opens on the next LinkPoll, like a real connect a few events later */
	pos = 0;
	FtrSet(appCreator, ftrFakePos, 0);
	ackLen = ackPos = 0;
}

void LinkStop(Link *l)
{
	l->state = LINK_IDLE;
}

Boolean LinkPoll(Link *l)
{
	UInt8 b[7];
	UInt16 n = 0;
	UInt32 saved;

	if (l->state == LINK_CONNECTING) {
		l->state = LINK_OPEN;
		LinkOpened(l);
		return true;
	}
	if (l->state != LINK_OPEN)
		return false;
	if (FtrGet(appCreator, ftrFakePos, &saved) == errNone)
		pos = (UInt16)saved;
	if (pos == 0 || script[pos - 1] == '\n') /* acks only between script lines */
		while (n < sizeof(b) && ackPos < ackLen)
			b[n++] = (UInt8)acks[ackPos++];
	while (n < sizeof(b) && script[pos]) { /* small reads: lines arrive split */
		b[n++] = (UInt8)script[pos++];
		if (b[n - 1] == '\n')
			break;
	}
	FtrSet(appCreator, ftrFakePos, pos);
	if (n)
		LinkReceived(l, b, n);
	return script[pos] || ackPos < ackLen;
}

/* Acks "REPLY\t<seq>\t..." and "DISMISS\t<seq>\t...". */
Boolean LinkSend(Link *l, const void *buf, UInt16 len)
{
	const Char *s = buf, *p;

	if (l->state != LINK_OPEN)
		return false;
	if (StrNCompare(s, "REPLY\t", 6) && StrNCompare(s, "DISMISS\t", 8))
		return true;
	p = StrChr(s, '\t') + 1;
	if (ackLen + 32 > sizeof(acks))
		return true;
	StrCopy(acks + ackLen, "ACK\t");
	ackLen += 4;
	while (*p != '\t' && *p != '\n' && (UInt16)(p - s) < len)
		acks[ackLen++] = *p++;
	acks[ackLen++] = '\n';
	return true;
}
