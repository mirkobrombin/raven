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

static void hear(session *self, const SOCKADDR_IN *from, BYTE *bytes, DWORD size)
{
	const BOOL listens = self->state == HOSTS || (self->state == PLAYS && self->role == IS_PEER);
	const DWORD signs = self->about.dwFlags & DPNSESSION_FULL_SIGNED ? SIGNS_FULLY : self->about.dwFlags & DPNSESSION_FAST_SIGNED ? SIGNS_FAST : SIGNS_NOTHING;
	line *known, *heard;
	if (size < 4)
		return;
	if (!bytes[0]) {
		if (bytes[1] == 2)
			hear_query(self, from, bytes, size);
		else if (bytes[1] == 3)
			hear_response(self, from, bytes, size);
		return;
	}
	known = line_to(self, from);
	heard = hear_packet(self, known, from, bytes, size, listens, signs);
	if (heard && heard != known) {
		if (!(heard->context = make_room(sizeof(link)))) {
			drop_line(heard);
			return;
		}
		((link *)heard->context)->kind = FROM_SOMEBODY;
		heard->next = self->lines;
		self->lines = heard;
	}
}

static void read_socket(session *self, SOCKET from, BYTE *bytes)
{
	SOCKADDR_IN there;
	int room = sizeof there, size;
	DWORD count = 0;
	/* Errors that an earlier packet caused elsewhere end nothing. */
	while (from != INVALID_SOCKET && count++ < 256) {
		size = recvfrom(from, (char *)bytes, 0x10000, 0, (SOCKADDR *)&there, &room);
		if (size > 0)
			hear(self, &there, bytes, size);
		else if (size < 0 && WSAGetLastError() == WSAEWOULDBLOCK)
			break;
		room = sizeof there;
	}
}

static void drop_ended_lines(session *self, BOOL all)
{
	line **place = &self->lines;
	while (*place) {
		line *const one = *place;
		if (one->state == LINE_ENDED || all) {
			*place = one->next;
			if (one->state != LINE_ENDED)
				lose_line(self, one, DPNERR_NOCONNECTION);
			give_back(one->context);
			one->context = NULL;
			drop_line(one);
		} else
			place = &one->next;
	}
}

static DWORD WINAPI wire_thread(void *context)
{
	session *const self = context;
	BYTE *const bytes = make_room(0x10000);
	while (bytes && !self->worker_ends) {
		DWORD wait = 1000, now;
		line *one;
		EnterCriticalSection(&self->lock);
		read_socket(self, self->socket, bytes);
		read_socket(self, self->asked, bytes);
		now = GetTickCount();
		for (one = self->lines; one; one = one->next)
			tend_line(one, now, &wait);
		tend_searches(self, now, &wait);
		tend_table(self, now, &wait);
		drop_ended_lines(self, FALSE);
		LeaveCriticalSection(&self->lock);
		WaitForSingleObject(self->wakes, wait);
	}
	give_back(bytes);
	return 0;
}

/* ---- sockets ---- */
