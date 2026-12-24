/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: the sockets of a session, the thread that listens to them, and what the reliable protocol asks of its owner. */
#include "session.h"

/* ---- the owner of the lines ---- */

const line_limits *limits_of(void *owner) { return &((session *)owner)->limits; }

void send_datagram(session *self, const SOCKADDR_IN *to, const BYTE *bytes, DWORD size)
{
	if (self->socket != INVALID_SOCKET)
		sendto(self->socket, (const char *)bytes, size, 0, (const SOCKADDR *)to, sizeof *to);
}

void line_out(void *owner, const SOCKADDR_IN *to, const BYTE *bytes, DWORD size) { send_datagram(owner, to, bytes, size); }

line *new_link(session *self, const SOCKADDR_IN *there, link_kind kind, DPNID id)
{
	link *const about = make_room(sizeof *about);
	line *made;
	if (!about)
		return NULL;
	about->kind = kind;
	about->id = id;
	if (!(made = call_line(self, there, self->about.dwFlags & DPNSESSION_FULL_SIGNED ? SIGNS_FULLY : self->about.dwFlags & DPNSESSION_FAST_SIGNED ?
		SIGNS_FAST : SIGNS_NOTHING, about))) {
		give_back(about);
		return NULL;
	}
	made->next = self->lines;
	self->lines = made;
	SetEvent(self->wakes);
	return made;
}

void line_opened(line *self)
{
	session *const owner = self->owner;
	link *const at = self->context;
	entry *one;
	letter made;
	if (!at || at->kind == FROM_SOMEBODY)
		return;
	if (at->kind == TO_HOST) {
		send_hello(owner, self);
		return;
	}
	/* The one that was called learns who calls. */
	one = player_of(owner, at->id);
	if (!one || one->line || !owner->own) {
		end_line(self);
		return;
	}
	at->player = one;
	at->welcomed = TRUE;
	one->line = self;
	start_letter(&made, SAYS_WHO);
	put_number(&made, owner->own->id);
	say(owner, self, &made);
	drop_letter(&made);
	tell_player(owner, one);
}

void line_ended(line *self, HRESULT status) { lose_line(self->owner, self, status); }

/* ---- packets ---- */

static line *line_to(session *self, const SOCKADDR_IN *there)
{
	line *one = self->lines;
	while (one && (one->state == LINE_ENDED || one->there.sin_addr.s_addr != there->sin_addr.s_addr || one->there.sin_port != there->sin_port))
		one = one->next;
	return one;
}
