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

/* Gives the packet its number, and sends it. */
static void send_new(line *self, sending *message, const BYTE *bytes, DWORD size, BYTE command, BYTE control)
{
	frame *const made = make_room(sizeof *made), **link;
	const DWORD now = GetTickCount();
	if (!made) {
		finish_line(self, DPNERR_OUTOFMEMORY);
		return;
	}
	made->message = message;
	made->bytes = bytes;
	made->size = size;
	made->command = command;
	made->control = control;
	made->sequence = self->next_send++;
	for (link = &self->flight; *link; link = &(*link)->next)
		;
	*link = made;
	++self->in_flight;
	if ((command & LINE_RELIABLE) && size)
		remember_payload(&self->ours, made->sequence, bytes, size);
	send_frame(self, made, now);
	if (made->sequence == 255)
		change_secret(&self->ours);
}

/* ---- messages ---- */

static sending *next_message(line *self)
{
	int index;
	for (index = 0; index < PRIORITIES; ++index)
		if (self->waiting[index]) {
			sending *const one = self->waiting[index];
			self->waiting[index] = one->next;
			one->next = NULL;
			if (index == PRIORITY_HIGH)
				++self->info.dwMessagesTransmittedHighPriority;
			else if (index == PRIORITY_NORMAL)
				++self->info.dwMessagesTransmittedNormalPriority;
			else
				++self->info.dwMessagesTransmittedLowPriority;
			return one;
		}
	return NULL;
}

static BOOL has_more(const line *self) { return self->current || self->waiting[0] || self->waiting[1] || self->waiting[2]; }

void push_frames(line *self)
{
	while (self->state == LINE_OPEN && !self->end_sent && self->in_flight < self->window) {
		sending *message = self->current ? self->current : next_message(self);
		BYTE command = COMMAND_DATA;
		const BYTE *bytes;
		DWORD size;
		if (!message) {
			if (self->ends) {
				self->end_sent = TRUE;
				send_new(self, NULL, NULL, 0, COMMAND_DATA | LINE_RELIABLE | LINE_IN_ORDER | COMMAND_POLL | COMMAND_NEW | COMMAND_END, CONTROL_LAST);
			}
			return;
		}
		bytes = message->bytes + message->given;
		size = message->size - message->given < LARGEST_PIECE ? message->size - message->given : LARGEST_PIECE;
		command |= message->flags & (LINE_RELIABLE | LINE_IN_ORDER | LINE_USER_1 | LINE_USER_2);
		if (!message->given)
			command |= COMMAND_NEW;
		message->given += size;
		++message->frames;
		message->whole = message->given == message->size;
		self->current = message->whole ? NULL : message;
		if (message->whole)
			command |= COMMAND_END;
		/* Whoever waits for the answer asks for it at once. */
		if (self->in_flight + 1 >= self->window || !has_more(self))
			command |= COMMAND_POLL;
		send_new(self, message, bytes, size, command, 0);
	}
}

void send_on_line(line *self, sending *message, DWORD priority)
{
	sending **link = &self->waiting[priority];
	if (self->state != LINE_OPEN || self->ends) {
		line_sent(self, message, DPNERR_NOCONNECTION);
		return;
	}
	message->started = GetTickCount();
	while (*link)
		link = &(*link)->next;
	message->next = NULL;
	*link = message;
	push_frames(self);
}

BOOL take_back(line *self, sending *message, HRESULT why)
{
	int index;
	sending **link;
	for (index = 0; index < PRIORITIES; ++index)
		for (link = &self->waiting[index]; *link; link = &(*link)->next)
			if (*link == message) {
				*link = message->next;
				line_sent(self, message, why);
				return TRUE;
			}
	return FALSE;
}

void send_keep_alive(line *self)
{
	const BOOL names_session = self->version >= KEEP_ALIVE_VERSION;
	if (self->state == LINE_OPEN && !self->end_sent && !self->current && self->in_flight < WINDOW)
		send_new(self, NULL, NULL, 0, COMMAND_DATA | LINE_RELIABLE | LINE_IN_ORDER | COMMAND_END | (names_session ? COMMAND_POLL : COMMAND_POLL | COMMAND_NEW),
			names_session ? CONTROL_KEEP_ALIVE : 0);
}

void count_waiting(const line *self, DWORD priorities, DWORD *messages, DWORD *bytes)
{
	const sending *one;
	int index;
	for (index = 0; index < PRIORITIES; ++index)
		for (one = self->waiting[index]; one && (priorities >> index & 1); one = one->next) {
			++*messages;
			*bytes += one->size;
		}
}

/* ---- answers ---- */

void send_acknowledgment(line *self)
{
	BYTE packet[48] = {COMMAND_FRAME, CODE_SACK, SACK_ANSWERS, self->retried, self->next_send, self->next_receive};
	const DWORD now = GetTickCount();
	DWORD at = 12;
	memcpy(packet + 8, &now, sizeof now);
	at = put_masks(packet, at, &packet[2], SACK_KEPT_LOW, kept_packets(self), lost_packets(self, self->next_send));
	if (self->signs != SIGNS_NOTHING) {
		const DWORD place = at;
		ULONGLONG made;
		at += sizeof made;
		made = sign(self, FALSE, self->next_send, packet, at, place);
		memcpy(packet + place, &made, sizeof made);
	}
	self->owes_answer = FALSE;
	line_out(self->owner, &self->there, packet, at);
}

/* The packet does not have to be sent again. */
static void settle(line *self, frame *one, DWORD now)
{
	sending *const message = one->message;
	if (one->control & CONTROL_LAST)
		self->end_known = TRUE;
	one->message = NULL;
	one->bytes = NULL;
	one->size = 0;
	if (!message)
		return;
	if (!message->rtt)
		message->rtt = now - one->first_sent + 1;
	message->retries += one->tries - 1;
	if (!--message->frames && message->whole)
		line_sent(self, message, DPN_OK);
}

void take_acknowledgment(line *self, BYTE next, ULONGLONG kept)
{
	const DWORD now = GetTickCount();
	BYTE count = self->flight ? next - self->flight->sequence : 0;
	frame *one;
	if (count > self->in_flight)
		return;
	while (count-- && self->flight) {
		one = self->flight;
		self->flight = one->next;
		--self->in_flight;
		if (one->tries == 1 && !one->kept && !one->lost && !count)
			self->rtt = (self->rtt * 7 + (now - one->first_sent)) / 8;
		if (self->window < WINDOW)
			++self->window;
		if (!one->kept && !one->lost)
			settle(self, one, now);
		give_back(one);
	}
	for (one = self->flight; one && kept; one = one->next) {
		const BYTE behind = one->sequence - next - 1;
		if (behind < WINDOW && (kept >> behind & 1) && !one->kept) {
			if (!one->lost)
				settle(self, one, now);
			one->kept = TRUE;
		}
	}
	/* Others arrived, so the first one is likely gone. */
	if (kept && self->flight && !self->flight->hurried) {
		self->flight->hurried = TRUE;
		if ((LONG)(self->flight->due - now) > HURRY)
			self->flight->due = now + HURRY;
	}
	push_frames(self);
}

/* ---- what is due ---- */

static BOOL is_due(DWORD now, DWORD when) { return (LONG)(now - when) >= 0; }

static void expire_messages(line *self, DWORD now, DWORD *wait)
{
	int index;
	for (index = 0; index < PRIORITIES; ++index) {
		sending **link = &self->waiting[index];
		while (*link) {
			sending *const one = *link;
			if (one->may_expire && is_due(now, one->expires)) {
				*link = one->next;
				if (index == PRIORITY_HIGH)
					++self->info.dwMessagesTimedOutHighPriority;
				else if (index == PRIORITY_NORMAL)
					++self->info.dwMessagesTimedOutNormalPriority;
				else
					++self->info.dwMessagesTimedOutLowPriority;
				line_sent(self, one, DPNERR_TIMEDOUT);
				continue;
			}
			if (one->may_expire && one->expires - now < *wait)
				*wait = one->expires - now;
			link = &one->next;
		}
	}
}

BOOL tend_frames(line *self, DWORD now, DWORD *wait)
{
	const DWORD most = limits_of(self->owner)->send_retries;
	BOOL slower = FALSE;
	frame *one;
	for (one = self->flight; one; one = one->next) {
		if (one->kept)
			continue;
		if (is_due(now, one->due)) {
			if (one->tries > most)
				return FALSE;
			if (one->command & LINE_RELIABLE) {
				send_frame(self, one, now);
				slower = TRUE;
			} else {
				if (!one->lost) {
					++self->info.dwPacketsDropped;
					self->info.dwBytesDropped += one->size;
					settle(self, one, now);
					one->lost = TRUE;
				}
				/* The other side has to hear that it need not wait for this one. */
				++one->tries;
				one->due = now + pause_after(self, one->tries);
				if (!self->owes_answer) {
					self->owes_answer = TRUE;
					self->answer_due = now + LOST_PAUSE;
				}
			}
		}
		if (one->due - now < *wait)
			*wait = one->due - now;
	}
	if (slower)
		self->window = self->window > 4 ? self->window / 2 : 2;
	expire_messages(self, now, wait);
	push_frames(self);
	if (self->state == LINE_OPEN && self->owes_answer) {
		if (is_due(now, self->answer_due))
			send_acknowledgment(self);
		else if (self->answer_due - now < *wait)
			*wait = self->answer_due - now;
	}
	return TRUE;
}
