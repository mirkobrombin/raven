/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: how a line opens and ends, and what is due when. */
#include "packet.h"

/* A line that has said it ends needs one answer; who has not given it by then is likely gone. */
enum { LONGEST_WAIT = 3000 };

static BOOL passed(DWORD now, DWORD when) { return (LONG)(now - when) >= 0; }

static void wait_until(DWORD now, DWORD when, DWORD *wait)
{
	const DWORD left = passed(now, when) ? 0 : when - now;
	if (left < *wait)
		*wait = left;
}

/* ---- the handshake ---- */

static void send_greeting(line *self, BYTE code, BYTE command)
{
	greeting made = {.command = command, .code = code, .message = self->message, .answers = self->answers, .version = OUR_VERSION, .session = self->session,
		.time = GetTickCount()};
	line_out(self->owner, &self->there, (const BYTE *)&made, sizeof made);
}

static line *new_line(void *owner, const SOCKADDR_IN *there, BOOL outbound, DWORD signs)
{
	line *const made = make_room(sizeof *made);
	if (made) {
		made->owner = owner;
		made->there = *there;
		made->outbound = outbound;
		made->signs = signs;
		made->window = 2;
		made->rtt = 200;
		made->last_heard = GetTickCount();
		made->info.dwSize = sizeof made->info;
	}
	return made;
}

/* The call begins with begin_call, or gives up waiting for the line before it when it is due. */
line *make_call(void *owner, const SOCKADDR_IN *there, DWORD signs, void *context)
{
	line *const made = new_line(owner, there, TRUE, signs);
	if (made) {
		made->context = context;
		made->state = LINE_WAITS;
		made->due = GetTickCount() + LONGEST_WAIT;
		made->session = (DWORD)random_secret();
		if (!made->session)
			made->session = 1;
	}
	return made;
}

void begin_call(line *self)
{
	self->state = LINE_CALLS;
	self->due = GetTickCount() + limits_of(self->owner)->connect_timeout;
	send_greeting(self, CODE_CONNECT, COMMAND_FRAME | COMMAND_POLL);
}

static void open_line(line *self, DWORD version)
{
	self->state = LINE_OPEN;
	self->version = version < OUR_VERSION ? version : OUR_VERSION;
	self->tries = 0;
	self->last_heard = GetTickCount();
	line_opened(self);
}

/* The listener keeps nothing of somebody who only called: what it has to know comes back in this cookie. It holds for a minute or two. */
static ULONGLONG cookie_of(const SOCKADDR_IN *from, DWORD session, BOOL earlier)
{
	static ULONGLONG secret;
	const struct {
		ULONGLONG secret;
		DWORD address, port, session, minute;
	} parts = {secret ? secret : (secret = random_secret()), from->sin_addr.s_addr, from->sin_port, session, GetTickCount() / 60000 - earlier};
	return digest(&parts, sizeof parts, NULL, 0);
}

static void send_signed(void *owner, const SOCKADDR_IN *to, const signed_greeting *like)
{
	line_out(owner, to, (const BYTE *)like, sizeof *like);
}

/* The connector chooses the secrets of both sides. */
static void confirm_signed(line *self, const signed_greeting *theirs)
{
	const BOOL full = self->signs == SIGNS_FULLY;
	const signed_greeting made = {.head = {.command = COMMAND_FRAME, .code = CODE_CONNECTED_SIGNED, .message = self->message,
		.answers = theirs->head.message, .version = OUR_VERSION, .session = self->session, .time = GetTickCount()}, .cookie = theirs->cookie,
		.sender = self->ours.modifier, .receiver = self->theirs.modifier, .options = full ? 2 : 1, .echo = theirs->head.time};
	send_signed(self->owner, &self->there, &made);
}

static void begin_secrets(secrets *self, ULONGLONG value)
{
	self->now = self->before = self->modifier = value;
	self->modified = FALSE;
}

static line *hear_signed(void *owner, line *found, const SOCKADDR_IN *from, const signed_greeting *packet, BOOL listens, DWORD signs)
{
	const BOOL poll = (packet->head.command & COMMAND_POLL) != 0;
	if (found && found->outbound && found->session == packet->head.session && poll && found->signs != SIGNS_NOTHING &&
		(packet->options & 3) == (found->signs == SIGNS_FULLY ? 2u : 1u)) {
		if (found->state == LINE_CALLS) {
			begin_secrets(&found->ours, random_secret());
			begin_secrets(&found->theirs, random_secret());
			confirm_signed(found, packet);
			open_line(found, packet->head.version);
			/* The listener only makes its side when something of ours arrives, so it hears more than the one confirmation. */
			send_keep_alive(found);
		} else if (found->state == LINE_OPEN && !found->next_receive)
			confirm_signed(found, packet);
		return found;
	}
	if (!found && listens && !poll && signs != SIGNS_NOTHING && packet->sender && packet->receiver &&
		(packet->options & 3) == (signs == SIGNS_FULLY ? 2u : 1u) &&
		(packet->cookie == cookie_of(from, packet->head.session, FALSE) || packet->cookie == cookie_of(from, packet->head.session, TRUE)) &&
		(found = new_line(owner, from, FALSE, signs))) {
		found->session = packet->head.session;
		begin_secrets(&found->theirs, packet->sender);
		begin_secrets(&found->ours, packet->receiver);
		open_line(found, packet->head.version);
		send_keep_alive(found);
	}
	return found;
}

static line *hear_connect(void *owner, line *found, const SOCKADDR_IN *from, const greeting *packet, BOOL listens, DWORD signs)
{
	if (found) {
		if (found->state == LINE_ANSWERS && found->session == packet->session) {
			found->answers = packet->message;
			send_greeting(found, CODE_CONNECTED, COMMAND_FRAME | COMMAND_POLL);
		}
		return found;
	}
	if (!listens || (signs != SIGNS_NOTHING && (!packet->session || (packet->version & 0xffff) < 6)))
		return NULL;
	if (signs != SIGNS_NOTHING) {
		const signed_greeting made = {.head = {.command = COMMAND_FRAME | COMMAND_POLL, .code = CODE_CONNECTED_SIGNED, .answers = packet->message,
			.version = OUR_VERSION, .session = packet->session, .time = GetTickCount()}, .cookie = cookie_of(from, packet->session, FALSE),
			.options = signs == SIGNS_FULLY ? 2 : 1};
		send_signed(owner, from, &made);
		return NULL;
	}
	if ((found = new_line(owner, from, FALSE, signs))) {
		found->state = LINE_ANSWERS;
		found->session = packet->session;
		found->answers = packet->message;
		found->version = packet->version;
		found->due = GetTickCount() + limits_of(owner)->connect_timeout;
		send_greeting(found, CODE_CONNECTED, COMMAND_FRAME | COMMAND_POLL);
	}
	return found;
}

static void hear_connected(line *self, const greeting *packet)
{
	const BOOL poll = (packet->command & COMMAND_POLL) != 0;
	if (!self || self->session != packet->session || self->signs != SIGNS_NOTHING)
		return;
	if (self->outbound && poll && (self->state == LINE_CALLS || self->state == LINE_OPEN)) {
		self->answers = packet->message;
		send_greeting(self, CODE_CONNECTED, COMMAND_FRAME);
		if (self->state == LINE_CALLS)
			open_line(self, packet->version);
	} else if (!self->outbound && !poll && self->state == LINE_ANSWERS)
		open_line(self, packet->version);
}

/* ---- the end ---- */

/* Tells the owner about every message that will not arrive any more. */
static void drop_messages(line *self, HRESULT why)
{
	int index;
	while (self->flight) {
		frame *const one = self->flight;
		self->flight = one->next;
		if (one->message && !--one->message->frames && one->message->whole)
			line_sent(self, one->message, one->kept ? DPN_OK : why);
		give_back(one);
	}
	self->in_flight = 0;
	if (self->current) {
		sending *const current = self->current;
		self->current = NULL;
		line_sent(self, current, why);
	}
	for (index = 0; index < PRIORITIES; ++index)
		while (self->waiting[index]) {
			sending *const one = self->waiting[index];
			self->waiting[index] = one->next;
			line_sent(self, one, why);
		}
}

void finish_line(line *self, HRESULT status)
{
	if (self->state == LINE_ENDED)
		return;
	self->state = LINE_ENDED;
	drop_messages(self, status == DPN_OK ? DPNERR_NOCONNECTION : status);
	line_ended(self, status);
}

void drop_line(line *self)
{
	DWORD index;
	if (!self)
		return;
	self->state = LINE_ENDED;
	drop_messages(self, DPNERR_NOCONNECTION);
	for (index = 0; index < WINDOW; ++index)
		give_back(self->slots[index].bytes);
	give_back(self->whole);
	give_back(self);
}

static void send_cut(line *self)
{
	cut_packet made = {.head = {.command = COMMAND_FRAME, .code = CODE_HARD_DISCONNECT, .message = ++self->message, .version = OUR_VERSION,
		.session = self->session, .time = GetTickCount()}};
	const BOOL is_signed = self->signs != SIGNS_NOTHING;
	made.head.answers = self->signs == SIGNS_FULLY ? self->next_send : 0;
	if (is_signed)
		made.signature = sign(self, FALSE, made.head.answers, (BYTE *)&made, sizeof made, FIELD_OFFSET(cut_packet, signature));
	line_out(self->owner, &self->there, (const BYTE *)&made, is_signed ? sizeof made : sizeof made.head);
}

void end_line(line *self)
{
	if (self->state != LINE_OPEN) {
		finish_line(self, DPN_OK);
		return;
	}
	self->ends = TRUE;
	push_frames(self);
}

void cut_line(line *self)
{
	if (self->state != LINE_OPEN) {
		finish_line(self, DPN_OK);
		return;
	}
	drop_messages(self, DPNERR_USERCANCEL);
	self->state = LINE_CUTS;
	self->tries = 1;
	self->due = GetTickCount() + 10;
	send_cut(self);
}

static void hear_cut(line *self, const BYTE *bytes, DWORD size)
{
	const greeting *const packet = (const greeting *)bytes;
	if (!self || self->session != packet->session || (self->state != LINE_OPEN && self->state != LINE_CUTS))
		return;
	if (self->signs != SIGNS_NOTHING && (size < sizeof(cut_packet) ||
		!is_signed_well(self, packet->answers, bytes, sizeof(cut_packet), FIELD_OFFSET(cut_packet, signature))))
		return;
	if (self->state == LINE_CUTS)
		finish_line(self, DPN_OK);
	else {
		int index;
		for (index = 0; index < 3; ++index)
			send_cut(self);
		finish_line(self, DPNERR_CONNECTIONLOST);
	}
}

/* ---- what is due ---- */

void tend_line(line *self, DWORD now, DWORD *wait)
{
	const line_limits *const limits = limits_of(self->owner);
	DWORD next;
	switch (self->state) {
	case LINE_CALLS:
	case LINE_ANSWERS:
		if (passed(now, self->due)) {
			if (++self->tries > limits->connect_retries) {
				finish_line(self, DPNERR_NOCONNECTION);
				return;
			}
			++self->message;
			next = limits->connect_timeout << (self->tries < 6 ? self->tries : 6);
			self->due = now + (next < 5000 ? next : 5000);
			send_greeting(self, self->outbound ? CODE_CONNECT : CODE_CONNECTED, COMMAND_FRAME | COMMAND_POLL);
		}
		wait_until(now, self->due, wait);
		return;
	case LINE_CUTS:
		if (passed(now, self->due)) {
			if (self->tries++ >= limits->cuts) {
				finish_line(self, DPN_OK);
				return;
			}
			next = self->rtt / 2 < 10 ? 10 : self->rtt / 2;
			self->due = now + (next < limits->longest_cut ? next : limits->longest_cut);
			send_cut(self);
		}
		wait_until(now, self->due, wait);
		return;
	case LINE_OPEN:
		if (!tend_frames(self, now, wait)) {
			/* Whoever left first may not hear that we leave too. */
			finish_line(self, self->end_sent && self->end_heard ? DPN_OK : DPNERR_CONNECTIONLOST);
			return;
		}
		if (passed(now, self->last_heard + limits->keep_alive) && !self->in_flight && !self->ends) {
			send_keep_alive(self);
			self->last_heard = now;
		}
		wait_until(now, self->last_heard + limits->keep_alive, wait);
		return;
	default:
		return;
	}
}

line *hear_packet(void *owner, line *found, const SOCKADDR_IN *from, BYTE *bytes, DWORD size, BOOL listens, DWORD signs)
{
	const greeting *const packet = (const greeting *)bytes;
	if (size >= 4 && (bytes[0] & COMMAND_DATA)) {
		if (found && found->state == LINE_ANSWERS && found->signs == SIGNS_NOTHING)
			/* The confirmation was lost, and what came behind it says the same. */
			open_line(found, found->version);
		if (found && found->state == LINE_OPEN)
			hear_data(found, bytes, size);
		return found;
	}
	if (size < 12 || (bytes[0] != COMMAND_FRAME && bytes[0] != (COMMAND_FRAME | COMMAND_POLL)))
		return found;
	if (packet->code == CODE_SACK) {
		if (found && found->state == LINE_OPEN)
			hear_acknowledgment(found, bytes, size);
		return found;
	}
	if (size < sizeof *packet || packet->version >> 16 != OUR_VERSION >> 16)
		return found;
	switch (packet->code) {
	case CODE_CONNECT:
		return hear_connect(owner, found, from, packet, listens, signs);
	case CODE_CONNECTED:
		hear_connected(found, packet);
		return found;
	case CODE_CONNECTED_SIGNED:
		return size < sizeof(signed_greeting) ? found : hear_signed(owner, found, from, (const signed_greeting *)bytes, listens, signs);
	case CODE_HARD_DISCONNECT:
		hear_cut(found, bytes, size);
		return found;
	default:
		return found;
	}
}
