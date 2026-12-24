/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: the way in of a line, [MC-DPL8R] 3.1.5.2. */
#include "packet.h"

enum { ANSWER_PAUSE = 100, SHORT_PAUSE = 20, MOST_PAYLOADS = 32 };

static early *slot_of(line *self, BYTE sequence) { return &self->slots[sequence % WINDOW]; }

ULONGLONG kept_packets(const line *self)
{
	ULONGLONG made = 0;
	int index;
	for (index = 1; index < WINDOW; ++index)
		if (self->slots[(BYTE)(self->next_receive + index) % WINDOW].here)
			made |= 1ull << (index - 1);
	return made;
}

static void owe_answer(line *self, DWORD pause)
{
	const DWORD due = GetTickCount() + pause;
	if (!self->owes_answer || (LONG)(self->answer_due - due) > 0) {
		self->owes_answer = TRUE;
		self->answer_due = due;
	}
}

/* ---- messages ---- */

static void give(line *self, const BYTE *bytes, DWORD size, DWORD flags)
{
	++self->info.dwMessagesReceived;
	line_heard(self, bytes, size, flags & (LINE_RELIABLE | LINE_IN_ORDER | LINE_USER_1 | LINE_USER_2 | LINE_COALESCED));
}

/* Several messages in one packet: their headers of two bytes come first, and each message begins at a multiple of four. */
static void give_coalesced(line *self, const BYTE *bytes, DWORD size, BYTE sequence)
{
	DWORD count = 0, at, index;
	while (count < MOST_PAYLOADS && 2 * count + 2 <= size && !(bytes[2 * count + 1] & 0x01))
		++count;
	if (count == MOST_PAYLOADS || 2 * count + 2 > size)
		return;
	++count;
	at = (2 * count + 3) & ~3u;
	for (index = 0; index < count && self->state == LINE_OPEN; ++index) {
		const BYTE command = bytes[2 * index + 1];
		const DWORD length = bytes[2 * index] | (command & 0x38) << 5;
		if (at > size || length > size - at)
			return;
		if (command & LINE_RELIABLE)
			remember_payload(&self->theirs, sequence, bytes + at, length);
		give(self, bytes + at, length, command | LINE_COALESCED);
		at = (at + length + 3) & ~3u;
	}
}

static BOOL collect(line *self, const BYTE *bytes, DWORD size)
{
	if (size > limits_of(self->owner)->largest || self->whole_size > limits_of(self->owner)->largest - size)
		return FALSE;
	if (self->whole_size + size > self->whole_room) {
		const DWORD room = (self->whole_size + size) * 2;
		BYTE *const made = make_room(room);
		if (!made)
			return FALSE;
		memcpy(made, self->whole, self->whole_size);
		give_back(self->whole);
		self->whole = made;
		self->whole_room = room;
	}
	memcpy(self->whole + self->whole_size, bytes, size);
	self->whole_size += size;
	return TRUE;
}
