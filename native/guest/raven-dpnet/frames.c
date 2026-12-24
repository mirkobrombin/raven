/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: the way out of a line, [MC-DPL8R] 3.1.4.4 and 3.1.6. */
#include "packet.h"

/* The recommended pauses before an answer that no data takes along, and before the numbers of lost packets go out. */
enum { ANSWER_PAUSE = 100, LOST_PAUSE = 40, HURRY = 10 };

/* ---- one packet ---- */

/* Bit n is the packet n + 1 before `sequence`, which is never sent again. */
static ULONGLONG lost_packets(const line *self, BYTE sequence)
{
	ULONGLONG made = 0;
	const frame *one;
	for (one = self->flight; one && one->sequence != sequence; one = one->next) {
		const BYTE back = sequence - 1 - one->sequence;
		if (one->lost && !one->kept && back < WINDOW)
			made |= 1ull << back;
	}
	return made;
}

/* Adds the halves of the masks that have bits, whose flags are four neighbours from `flag` on. */
static DWORD put_masks(BYTE *out, DWORD at, BYTE *flags, BYTE flag, ULONGLONG kept, ULONGLONG lost)
{
	const DWORD halves[4] = {(DWORD)kept, (DWORD)(kept >> 32), (DWORD)lost, (DWORD)(lost >> 32)};
	int index;
	for (index = 0; index < 4; ++index)
		if (halves[index]) {
			*flags |= flag << index;
			memcpy(out + at, &halves[index], sizeof halves[index]);
			at += sizeof halves[index];
		}
	return at;
}

static DWORD pause_after(const line *self, DWORD tries)
{
	const DWORD longest = limits_of(self->owner)->longest_retry;
	DWORD pause = self->rtt * 5 / 2 + ANSWER_PAUSE;
	pause = tries <= 3 ? pause * tries : (pause * 3) << (tries - 3 < 8 ? tries - 3 : 8);
	return pause < longest ? pause : longest;
}

static void send_frame(line *self, frame *one, DWORD now)
{
	BYTE packet[LARGEST_PIECE + 64];
	const BOOL again = one->tries != 0;
	DWORD at = 4, place = 0;
	packet[0] = one->command;
	packet[1] = one->control | (again ? CONTROL_RETRY : 0);
	packet[2] = one->sequence;
	packet[3] = self->next_receive;
	at = put_masks(packet, at, &packet[1], CONTROL_KEPT_LOW, kept_packets(self), lost_packets(self, one->sequence));
	if (self->signs != SIGNS_NOTHING) {
		place = at;
		at += sizeof(ULONGLONG);
	}
	if (one->control & CONTROL_KEEP_ALIVE) {
		memcpy(packet + at, &self->session, sizeof self->session);
		at += sizeof self->session;
	}
	memcpy(packet + at, one->bytes, one->size);
	at += one->size;
	if (place) {
		const ULONGLONG made = sign(self, again, one->sequence, packet, at, place);
		memcpy(packet + place, &made, sizeof made);
	}
	if (!again)
		one->first_sent = now;
	++one->tries;
	one->due = now + pause_after(self, one->tries);
	/* The packet carries the answer along. */
	self->owes_answer = FALSE;
	if (again) {
		++self->info.dwPacketsRetried;
		self->info.dwBytesRetried += one->size;
	} else if (one->command & LINE_RELIABLE) {
		++self->info.dwPacketsSentGuaranteed;
		self->info.dwBytesSentGuaranteed += one->size;
	} else {
		++self->info.dwPacketsSentNonGuaranteed;
		self->info.dwBytesSentNonGuaranteed += one->size;
	}
	line_out(self->owner, &self->there, packet, at);
}
