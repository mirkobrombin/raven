/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: the signatures of packets, [MC-DPL8R] 3.1.4.4 and 3.1.5.2.7. */
#include "packet.h"

static ULONGLONG digest_packet(const BYTE *bytes, DWORD size, DWORD place, ULONGLONG secret)
{
	BYTE copy[LARGEST_PIECE + 64];
	if (size > sizeof copy - sizeof secret)
		return 0;
	memcpy(copy, bytes, size);
	memset(copy + place, 0, sizeof(ULONGLONG));
	return digest(copy, size, &secret, sizeof secret);
}

ULONGLONG sign(line *self, BOOL retry, BYTE sequence, BYTE *bytes, DWORD size, DWORD place)
{
	const BOOL earlier = retry && self->next_send < 64 && sequence >= 192;
	if (self->signs != SIGNS_FULLY)
		return self->ours.now;
	return digest_packet(bytes, size, place, earlier ? self->ours.before : self->ours.now);
}

BOOL is_signed_well(line *self, BYTE sequence, const BYTE *bytes, DWORD size, DWORD place)
{
	/* The secret of the next round is made at number 192, before the numbers of this one are over. */
	const BOOL earlier = self->next_receive >= 192 || (self->next_receive < 64 && sequence >= 192);
	ULONGLONG given;
	memcpy(&given, bytes + place, sizeof given);
	if (self->signs != SIGNS_FULLY)
		return given == self->theirs.now;
	/* A packet with a number after the wrap was signed with the secret that the sender made there. */
	return given == digest_packet(bytes, size, place, earlier && !(self->next_receive >= 192 && sequence < 64) ? self->theirs.before : self->theirs.now);
}

void remember_payload(secrets *self, BYTE sequence, const BYTE *bytes, DWORD size)
{
	if (sequence < 192 && !self->modified) {
		self->modifier = digest(bytes, size, NULL, 0);
		self->modified = TRUE;
	}
}

void change_secret(secrets *self)
{
	const ULONGLONG before = self->now;
	self->now = digest(&before, sizeof before, &self->modifier, sizeof self->modifier);
	self->before = before;
	self->modified = FALSE;
}
