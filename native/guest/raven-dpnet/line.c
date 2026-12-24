/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: how a line opens and ends, and what is due when. */
#include "packet.h"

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

line *call_line(void *owner, const SOCKADDR_IN *there, DWORD signs, void *context)
{
	line *const made = new_line(owner, there, TRUE, signs);
	if (made) {
		made->context = context;
		made->state = LINE_CALLS;
		made->session = (DWORD)random_secret();
		if (!made->session)
			made->session = 1;
		made->due = GetTickCount() + limits_of(owner)->connect_timeout;
		send_greeting(made, CODE_CONNECT, COMMAND_FRAME | COMMAND_POLL);
	}
	return made;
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
