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

/* The next packet in order. */
static void take_packet(line *self, early *one, BYTE sequence)
{
	const BYTE command = one->command;
	if (one->dropped) {
		self->collects = FALSE;
		/* What follows without a beginning belongs to what is gone. */
		self->broken = TRUE;
		return;
	}
	if (one->control & CONTROL_LAST)
		self->end_heard = TRUE;
	if ((one->control & CONTROL_KEEP_ALIVE) || ((one->control & CONTROL_LAST) && !one->size) || one->given)
		return;
	if (one->control & CONTROL_COALESCED) {
		give_coalesced(self, one->bytes, one->size, sequence);
		return;
	}
	if ((command & LINE_RELIABLE) && one->size)
		remember_payload(&self->theirs, sequence, one->bytes, one->size);
	if (command & COMMAND_NEW) {
		self->broken = FALSE;
		self->collects = FALSE;
	} else if (self->broken) {
		self->broken = !(command & COMMAND_END);
		return;
	}
	if (!self->collects && (command & COMMAND_END)) {
		give(self, one->bytes, one->size, command);
		return;
	}
	if (!self->collects) {
		self->collects = TRUE;
		self->whole_size = 0;
		self->whole_flags = command;
	}
	if (!collect(self, one->bytes, one->size)) {
		finish_line(self, DPNERR_CONNECTIONLOST);
		return;
	}
	if (command & COMMAND_END) {
		/* The one that hears it may bring the next message in. */
		BYTE *const whole = self->whole;
		self->whole = NULL;
		self->whole_room = 0;
		self->collects = FALSE;
		give(self, whole, self->whole_size, self->whole_flags);
		give_back(whole);
	}
}

static void take_in_order(line *self)
{
	while (self->state == LINE_OPEN && !self->end_heard && slot_of(self, self->next_receive)->here) {
		early one = *slot_of(self, self->next_receive);
		const BYTE sequence = self->next_receive++;
		memset(slot_of(self, sequence), 0, sizeof one);
		take_packet(self, &one, sequence);
		give_back(one.bytes);
		if (self->next_receive == 192)
			change_secret(&self->theirs);
	}
}

/* ---- packets ---- */

/* Reads the masks whose flags are four neighbours, and gives the place behind them, or 0 when they do not fit. */
static DWORD read_masks(const BYTE *bytes, DWORD size, DWORD at, BYTE flags, ULONGLONG *kept, ULONGLONG *lost)
{
	DWORD halves[4] = {0};
	int index;
	for (index = 0; index < 4; ++index)
		if (flags >> index & 1) {
			if (at + sizeof halves[index] > size)
				return 0;
			memcpy(&halves[index], bytes + at, sizeof halves[index]);
			at += sizeof halves[index];
		}
	*kept = halves[0] | (ULONGLONG)halves[1] << 32;
	*lost = halves[2] | (ULONGLONG)halves[3] << 32;
	return at;
}

/* The packets before `sequence` that will never come count as arrived. */
static void skip_lost(line *self, BYTE sequence, ULONGLONG lost)
{
	int index;
	for (index = 0; index < WINDOW && lost; ++index, lost >>= 1) {
		const BYTE one = sequence - 1 - index;
		early *const slot = slot_of(self, one);
		if ((lost & 1) && (BYTE)(one - self->next_receive) < WINDOW && !slot->here)
			slot->here = slot->dropped = TRUE;
	}
}

/* What there is to say once the packets are taken. */
static void answer(line *self, BOOL at_once, BOOL soon)
{
	if (self->state != LINE_OPEN)
		return;
	if (self->end_heard) {
		self->ends = TRUE;
		push_frames(self);
		if (self->state != LINE_OPEN)
			return;
		send_acknowledgment(self);
		if (self->end_known)
			finish_line(self, DPN_OK);
		return;
	}
	if (at_once)
		send_acknowledgment(self);
	else
		owe_answer(self, soon ? SHORT_PAUSE : ANSWER_PAUSE);
}

void hear_data(line *self, BYTE *bytes, DWORD size)
{
	const BYTE command = bytes[0], sequence = bytes[2];
	BYTE control = bytes[1];
	const BYTE ahead = sequence - self->next_receive;
	early *const slot = slot_of(self, sequence);
	ULONGLONG kept, lost;
	DWORD at = read_masks(bytes, size, 4, control >> 4, &kept, &lost);
	BOOL poll = (command & COMMAND_POLL) != 0, soon = ahead != 0;
	if (!at)
		return;
	if (self->signs != SIGNS_NOTHING) {
		if (at + sizeof(ULONGLONG) > size || !is_signed_well(self, sequence, bytes, size, at))
			return;
		at += sizeof(ULONGLONG);
	}
	if (control & CONTROL_KEEP_ALIVE) {
		if (self->version >= KEEP_ALIVE_VERSION) {
			if (at + sizeof(DWORD) > size || memcmp(bytes + at, &self->session, sizeof(DWORD)))
				return;
			at = size;
		} else {
			control &= ~CONTROL_KEEP_ALIVE;
			poll = TRUE;
		}
	}
	self->last_heard = GetTickCount();
	self->retried = control & CONTROL_RETRY;
	take_acknowledgment(self, bytes[3], kept);
	if (self->state != LINE_OPEN)
		return;
	skip_lost(self, sequence, lost);
	if (ahead < WINDOW && !slot->here && !self->end_heard) {
		slot->bytes = make_room(size - at + 1);
		if (slot->bytes) {
			memcpy(slot->bytes, bytes + at, size - at);
			slot->size = size - at;
			slot->command = command;
			slot->control = control;
			slot->here = TRUE;
			if (command & LINE_RELIABLE) {
				++self->info.dwPacketsReceivedGuaranteed;
				self->info.dwBytesReceivedGuaranteed += slot->size;
			} else {
				++self->info.dwPacketsReceivedNonGuaranteed;
				self->info.dwBytesReceivedNonGuaranteed += slot->size;
			}
			/* A message that need not wait for those before it does not. */
			if (ahead && !(command & LINE_IN_ORDER) && (command & COMMAND_NEW) && (command & COMMAND_END) &&
				!(control & (CONTROL_COALESCED | CONTROL_LAST | CONTROL_KEEP_ALIVE))) {
				slot->given = TRUE;
				give(self, bytes + at, size - at, command);
			}
		}
	} else
		soon = TRUE;
	take_in_order(self);
	answer(self, poll, soon || kept_packets(self));
}

void hear_acknowledgment(line *self, BYTE *bytes, DWORD size)
{
	ULONGLONG kept, lost;
	const DWORD at = read_masks(bytes, size, 12, bytes[2] >> 1, &kept, &lost);
	if (!at)
		return;
	if (self->signs != SIGNS_NOTHING && (at + sizeof(ULONGLONG) > size || !is_signed_well(self, bytes[4], bytes, size, at)))
		return;
	self->last_heard = GetTickCount();
	take_acknowledgment(self, bytes[5], kept);
	if (self->state != LINE_OPEN)
		return;
	skip_lost(self, bytes[4], lost);
	take_in_order(self);
	if (lost)
		answer(self, FALSE, TRUE);
	else if (self->end_heard && self->end_known)
		finish_line(self, DPN_OK);
}
