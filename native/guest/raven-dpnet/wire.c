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

static line *line_to(session *self, const SOCKADDR_IN *there)
{
	line *one = self->lines;
	while (one && (one->state == LINE_ENDED || one->state == LINE_WAITS || one->there.sin_addr.s_addr != there->sin_addr.s_addr ||
		one->there.sin_port != there->sin_port))
		one = one->next;
	return one;
}

line *new_link(session *self, const SOCKADDR_IN *there, link_kind kind, DPNID id)
{
	link *const about = make_room(sizeof *about);
	line *made;
	if (!about)
		return NULL;
	about->kind = kind;
	about->id = id;
	if (!(made = make_call(self, there, self->about.dwFlags & DPNSESSION_FULL_SIGNED ? SIGNS_FULLY : self->about.dwFlags & DPNSESSION_FAST_SIGNED ?
		SIGNS_FAST : SIGNS_NOTHING, about))) {
		give_back(about);
		return NULL;
	}
	if (!line_to(self, there))
		begin_call(made);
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

/* A packet says from which machine it is, but not to which line it belongs: on both sides, the last words of one line would count for the next. */
static void begin_waiting_calls(session *self, DWORD now, DWORD *wait)
{
	line *one;
	for (one = self->lines; one; one = one->next) {
		line *const before = one->state == LINE_WAITS ? line_to(self, &one->there) : NULL;
		if (one->state != LINE_WAITS)
			continue;
		if (!before || (LONG)(now - one->due) >= 0) {
			if (before && before->ends)
				finish_line(before, DPNERR_CONNECTIONLOST);
			begin_call(one);
		}
		if (one->due - now < *wait)
			*wait = one->due - now;
	}
}

/* ---- packets ---- */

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
		begin_waiting_calls(self, now, &wait);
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

static SOCKET open_socket(session *self, WORD port, BOOL shared)
{
	const SOCKADDR_IN there = {.sin_family = AF_INET, .sin_port = htons(port)};
	const SOCKET made = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	const int yes = 1, room = 0x40000;
	if (made == INVALID_SOCKET)
		return INVALID_SOCKET;
	setsockopt(made, SOL_SOCKET, shared ? SO_REUSEADDR : SO_EXCLUSIVEADDRUSE, (const char *)&yes, sizeof yes);
	setsockopt(made, SOL_SOCKET, SO_BROADCAST, (const char *)&yes, sizeof yes);
	setsockopt(made, SOL_SOCKET, SO_RCVBUF, (const char *)&room, sizeof room);
	if (bind(made, (const SOCKADDR *)&there, sizeof there) || WSAEventSelect(made, self->wakes, FD_READ)) {
		closesocket(made);
		return INVALID_SOCKET;
	}
	return made;
}

/* The address by which others may know this machine. */
static void find_here(session *self)
{
	int size = sizeof self->here;
	char name[256];
	const HOSTENT *own;
	getsockname(self->socket, (SOCKADDR *)&self->here, &size);
	if (!self->here.sin_addr.s_addr && !gethostname(name, sizeof name) && (own = gethostbyname(name)) && own->h_addrtype == AF_INET && own->h_addr_list[0])
		memcpy(&self->here.sin_addr, own->h_addr_list[0], sizeof self->here.sin_addr);
	if (!self->here.sin_addr.s_addr)
		self->here.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
}

HRESULT open_wire(session *self, WORD port, BOOL searched)
{
	WSADATA about;
	WORD each;
	if (self->socket != INVALID_SOCKET)
		return DPN_OK;
	if (WSAStartup(MAKEWORD(2, 2), &about))
		return DPNERR_GENERIC;
	if (port)
		self->socket = open_socket(self, port, FALSE);
	/* A host without a port of its own takes the first free one where others look. */
	for (each = FIRST_PORT; !port && searched && self->socket == INVALID_SOCKET && each <= LAST_PORT; ++each)
		self->socket = open_socket(self, each, FALSE);
	if (!port && self->socket == INVALID_SOCKET)
		self->socket = open_socket(self, 0, FALSE);
	if (self->socket == INVALID_SOCKET) {
		WSACleanup();
		return DPNERR_INVALIDDEVICEADDRESS;
	}
	find_here(self);
	self->worker_ends = FALSE;
	if (!(self->worker = CreateThread(NULL, 0, wire_thread, self, 0, NULL))) {
		closesocket(self->socket);
		self->socket = INVALID_SOCKET;
		WSACleanup();
		return DPNERR_OUTOFMEMORY;
	}
	return DPN_OK;
}

void listen_for_queries(session *self)
{
	if (self->asked == INVALID_SOCKET && !(self->about.dwFlags & (DPNSESSION_NODPNSVR | DPNSESSION_NOENUMS)) && ntohs(self->here.sin_port) != DPNA_DPNSVR_PORT)
		self->asked = open_socket(self, DPNA_DPNSVR_PORT, TRUE);
	SetEvent(self->wakes);
}

/* Outside the lock, which the thread needs to end. */
void close_wire(session *self)
{
	if (self->socket == INVALID_SOCKET)
		return;
	self->worker_ends = TRUE;
	SetEvent(self->wakes);
	WaitForSingleObject(self->worker, INFINITE);
	CloseHandle(self->worker);
	self->worker = NULL;
	EnterCriticalSection(&self->lock);
	drop_ended_lines(self, TRUE);
	closesocket(self->socket);
	if (self->asked != INVALID_SOCKET)
		closesocket(self->asked);
	self->socket = self->asked = INVALID_SOCKET;
	LeaveCriticalSection(&self->lock);
	WSACleanup();
}
