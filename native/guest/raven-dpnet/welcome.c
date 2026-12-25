/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: how somebody comes into a session, [MC-DPL8CS] 2.2.1 and 3.1.5. */
#include "session.h"

/* ---- the one who joins ---- */

void send_hello(session *self, line *to)
{
	char *const url = url_of(&self->here);
	DWORD holes[5], index;
	letter made;
	start_letter(&made, SAYS_HELLO);
	put_number(&made, self->role == IS_CLIENT ? 2 : 4);
	put_number(&made, NET_VERSION);
	for (index = 0; index < 5; ++index)
		holes[index] = put_hole(&made);
	put(&made, &self->wanted.guidInstance, sizeof(GUID));
	put(&made, &self->wanted.guidApplication, sizeof(GUID));
	/* No other addresses are known. */
	put_hole(&made);
	fill_hole(&made, holes[4], url, url ? lstrlenA(url) + 1 : 0);
	fill_hole(&made, holes[3], self->hello, self->hello_size);
	fill_hole(&made, holes[2], self->wanted.pwszPassword, text_size(self->wanted.pwszPassword));
	fill_hole(&made, holes[1], self->data, self->data_size);
	fill_hole(&made, holes[0], self->name, text_size(self->name));
	say(self, to, &made);
	drop_letter(&made);
	give_back(url);
}

BOOL is_joining_by(const session *self, const line *by) { return self->state == JOINS && self->joins_by == by; }

static void join_ends(session *self, HRESULT status, const void *reply, DWORD size)
{
	operation *const what = self->joins;
	telling *one;
	if (!what)
		return;
	self->joins = NULL;
	self->joins_by = NULL;
	if (self->lobbied)
		IDirectPlay8LobbiedApplication_UpdateStatus(self->lobbied, self->lobby, SUCCEEDED(status) ? DPLSESSION_CONNECTED : DPLSESSION_COULDNOTCONNECT, 0);
	/* The program always hears it, a synchronous call returns the same. */
	if (!what->waits && (one = new_telling(DPN_MSGID_CONNECT_COMPLETE, sizeof one->what.connected))) {
		one->bytes = copy_bytes(reply, size);
		one->what.connected.hAsyncOp = what->handle;
		one->what.connected.pvUserContext = what->context;
		one->what.connected.hResultCode = status;
		one->what.connected.pvApplicationReplyData = one->bytes;
		one->what.connected.dwApplicationReplyDataSize = one->bytes ? size : 0;
		one->what.connected.dpnidLocal = self->own ? self->own->id : 0;
		tell(self, one);
		what->quiet = TRUE;
	}
	end_operation(self, what, status);
}

void join_failed(session *self, HRESULT why, const void *reply, DWORD size)
{
	if (self->state == JOINS)
		self->state = STAYS_ALONE;
	join_ends(self, why, reply, size);
}

static BOOL is_here(const SOCKADDR_IN *there) { return !there->sin_addr.s_addr || (ntohl(there->sin_addr.s_addr) >> 24) == 127; }

void hear_welcome(session *self, line *from, const view *what)
{
	link *const at = from->context;
	const DWORD entries = number_at(what, 104), memberships = number_at(what, 108);
	DPN_APPLICATION_DESC about;
	const BYTE *reply;
	DWORD reply_size, index;
	entry *one;
	letter made;
	if (!is_joining_by(self, from) || what->size < 112 || entries > (what->size - 112) / 48 ||
		memberships > (what->size - 112 - entries * 48) / 16 || !piece_at(what, 4, &reply, &reply_size) || !read_description(what, 12, &about))
		return;
	drop_description(&self->about);
	self->about = about;
	for (index = 0; index < entries; ++index)
		take_entry(self, what, 112 + index * 48);
	self->own = player_of(self, number_at(what, 92));
	for (one = self->entries; one; one = one->next)
		if (one->flags & ENTRY_HOST && !(one->flags & ENTRY_GROUP))
			self->host = one;
	if (!self->own || !self->host || self->own == self->host) {
		self->own = self->host = NULL;
		clear_table(self);
		join_failed(self, DPNERR_GENERIC, NULL, 0);
		end_line(from);
		return;
	}
	self->version = self->settled = number_at(what, 96);
	self->own->flags |= ENTRY_LOCAL;
	self->own->context = self->own_context;
	self->host->line = from;
	self->host->there = from->there;
	at->player = self->host;
	at->id = self->host->id;
	at->welcomed = TRUE;
	self->state = PLAYS;
	tell_player(self, self->own);
	tell_player(self, self->host);
	for (one = self->entries; one; one = one->next)
		if (one->flags & ENTRY_GROUP)
			tell_group(self, one);
	for (index = 0; index < memberships; ++index) {
		const DWORD place = 112 + entries * 48 + index * 16;
		entry *const player = player_of(self, number_at(what, place)), *const group = group_of(self, number_at(what, place + 4));
		if (player && group && !membership_of(self, group, player) && add_membership(self, group, player))
			tell_membership(self, group, player, TRUE);
	}
	start_letter(&made, SAYS_THANKS);
	say(self, from, &made);
	drop_letter(&made);
	join_ends(self, DPN_OK, reply, reply_size);
}

/* The host said that somebody new is there, who waits for a call. */
void call_player(session *self, entry *one)
{
	SOCKADDR_IN there = one->there;
	/* Somebody on the machine of the host is on that one, not on this. */
	if (is_here(&there) && self->host && self->host->line)
		there.sin_addr = self->host->line->there.sin_addr;
	new_link(self, &there, TO_PLAYER, one->id);
}

/* ---- the host ---- */

void tell_aborted(session *self, void *context)
{
	telling *const one = new_telling(DPN_MSGID_INDICATED_CONNECT_ABORTED, sizeof one->what.aborted);
	if (!one)
		return;
	one->what.aborted.pvPlayerContext = context;
	tell(self, one);
}

void send_back(session *self, void *buffer, void *context, HRESULT status)
{
	telling *const one = buffer ? new_telling(DPN_MSGID_RETURN_BUFFER, sizeof one->what.back) : NULL;
	if (!one)
		return;
	one->what.back.hResultCode = status;
	one->what.back.pvBuffer = buffer;
	one->what.back.pvUserContext = context;
	tell(self, one);
}

void refuse(session *self, line *who, HRESULT why, const void *reply, DWORD size)
{
	DWORD hole;
	letter made;
	start_letter(&made, SAYS_NO);
	put_number(&made, why);
	hole = put_hole(&made);
	fill_hole(&made, hole, reply, size);
	say(self, who, &made);
	drop_letter(&made);
	end_line(who);
}

/* A newcomer hears of everybody; a client only of the server and itself. */
static BOOL hears_of(const session *self, const entry *newcomer, const entry *one)
{
	return self->role == IS_PEER || one == newcomer || one == self->own;
}

static void send_welcome(session *self, entry *to, const void *reply, DWORD size)
{
	DWORD description[3], reply_hole, count = 0, memberships = 0, index = 0;
	const membership *each;
	const entry *one;
	DWORD (*holes)[3];
	letter made;
	for (one = self->entries; one; one = one->next)
		count += hears_of(self, to, one);
	for (each = self->role == IS_PEER ? self->memberships : NULL; each; each = each->next)
		++memberships;
	if (!(holes = make_room(count * sizeof *holes)))
		return;
	self->about.dwCurrentPlayers = count_players(self);
	start_letter(&made, SAYS_WELCOME);
	reply_hole = put_hole(&made);
	put_description(self, &made, description);
	put_number(&made, to->id);
	put_number(&made, self->version);
	put_number(&made, 0);
	put_number(&made, count);
	put_number(&made, memberships);
	for (one = self->entries; one; one = one->next)
		if (hears_of(self, to, one))
			put_entry(&made, one, holes[index++]);
	for (each = memberships ? self->memberships : NULL; each; each = each->next) {
		put_number(&made, each->player->id);
		put_number(&made, each->group->id);
		put_number(&made, each->version);
		put_number(&made, 0);
	}
	for (index = 0, one = self->entries; one; one = one->next) {
		char *url;
		if (!hears_of(self, to, one))
			continue;
		url = one == self->own || one->flags & ENTRY_GROUP || self->role != IS_PEER ? NULL : url_of(&one->there);
		fill_hole(&made, holes[index][2], url, url ? lstrlenA(url) + 1 : 0);
		fill_hole(&made, holes[index][1], one->data, one->data_size);
		fill_hole(&made, holes[index][0], one->name, text_size(one->name));
		give_back(url);
		++index;
	}
	fill_description(self, &made, description, TRUE);
	fill_hole(&made, reply_hole, reply, size);
	say(self, to->line, &made);
	drop_letter(&made);
	give_back(holes);
}

/* Puts the newcomer into the table, which everybody else hears of before the call. */
static entry *admit(session *self, line *who, const view *hello)
{
	entry one = {.id = next_id(self), .flags = (self->role == IS_PEER ? ENTRY_PEER : ENTRY_CLIENT) | ENTRY_CONNECTING, .version = self->version + 1,
		.net_version = number_at(hello, 8)};
	char *const url = url_of(&who->there);
	const BYTE *name, *data;
	DWORD name_size, data_size, holes[3];
	letter made;
	piece_at(hello, 12, &name, &name_size);
	piece_at(hello, 20, &data, &data_size);
	start_letter(&made, PLAYER_CAME);
	put_entry(&made, &one, holes);
	fill_hole(&made, holes[2], url, url ? lstrlenA(url) + 1 : 0);
	fill_hole(&made, holes[1], data, data_size);
	fill_hole(&made, holes[0], name, name_size);
	issue(self, &made);
	give_back(url);
	return player_of(self, one.id);
}

static HRESULT check_hello(const session *self, const view *what)
{
	const DWORD flags = number_at(what, 4), version = number_at(what, 8);
	const BYTE *piece;
	DWORD size, at;
	GUID identity;
	WCHAR *password;
	BOOL right;
	if (self->moves || self->state == LEAVES)
		return DPNERR_ALREADYCLOSING;
	if (!is_hosting(self))
		return DPNERR_NOTHOST;
	if (what->size < 84)
		return DPNERR_GENERIC;
	if (!(flags & (self->role == IS_PEER ? 4 : 2)))
		return DPNERR_INVALIDINTERFACE;
	if (!version || version > NET_VERSION)
		return DPNERR_INVALIDVERSION;
	for (at = 12; at < 52; at += 8)
		if (!piece_at(what, at, &piece, &size))
			return DPNERR_GENERIC;
	memcpy(&identity, what->bytes + 52, sizeof identity);
	if (!same(&identity, &GUID_NULL) && !same(&identity, &self->about.guidInstance))
		return DPNERR_INVALIDINSTANCE;
	memcpy(&identity, what->bytes + 68, sizeof identity);
	if (!same(&identity, &GUID_NULL) && !same(&identity, &self->about.guidApplication))
		return DPNERR_INVALIDAPPLICATION;
	if (self->about.dwFlags & DPNSESSION_REQUIREPASSWORD) {
		piece_at(what, 28, &piece, &size);
		password = text_of(piece, size);
		right = !lstrcmpW(password ? password : L"", self->about.pwszPassword ? self->about.pwszPassword : L"");
		give_back(password);
		if (!right)
			return DPNERR_INVALIDPASSWORD;
	}
	return self->about.dwMaxPlayers && count_players(self) >= self->about.dwMaxPlayers ? DPNERR_SESSIONFULL : DPN_OK;
}

/* The program answered whether it takes the newcomer. */
static void after_question(session *self, telling *one, HRESULT answer)
{
	const view hello = {one->bytes, one->size};
	void *const reply = one->what.asks.pvReplyData;
	const DWORD size = reply ? one->what.asks.dwReplyDataSize : 0;
	link *const at = one->line ? one->line->context : NULL;
	HRESULT status = DPN_OK;
	entry *made;
	if (one->what.asks.pAddressPlayer)
		IDirectPlay8Address_Release(one->what.asks.pAddressPlayer);
	if (one->what.asks.pAddressDevice)
		IDirectPlay8Address_Release(one->what.asks.pAddressDevice);
	if (at)
		at->asks = NULL;
	if (FAILED(answer)) {
		if (at)
			refuse(self, one->line, DPNERR_HOSTREJECTEDCONNECTION, reply, size);
	} else if (!at || FAILED(status = check_hello(self, &hello)) || !(made = admit(self, one->line, &hello))) {
		tell_aborted(self, one->what.asks.pvPlayerContext);
		if (at)
			refuse(self, one->line, FAILED(status) ? status : DPNERR_GENERIC, NULL, 0);
	} else {
		made->context = one->what.asks.pvPlayerContext;
		made->line = one->line;
		made->there = one->line->there;
		at->player = made;
		at->id = made->id;
		send_welcome(self, made, reply, size);
	}
	send_back(self, reply, one->what.asks.pvReplyContext, DPN_OK);
}

void hear_hello(session *self, line *from, const view *what)
{
	link *const at = from->context;
	const HRESULT status = check_hello(self, what);
	const BYTE *data;
	DWORD size;
	view kept;
	telling *one;
	if (at->kind != FROM_SOMEBODY || at->player || at->asks)
		return;
	if (FAILED(status) || !(one = new_telling(DPN_MSGID_INDICATE_CONNECT, sizeof one->what.asks))) {
		refuse(self, from, FAILED(status) ? status : DPNERR_GENERIC, NULL, 0);
		return;
	}
	if (!(one->bytes = copy_bytes(what->bytes, what->size))) {
		give_back(one);
		refuse(self, from, DPNERR_GENERIC, NULL, 0);
		return;
	}
	one->size = what->size;
	kept = (view){one->bytes, one->size};
	piece_at(&kept, 36, &data, &size);
	one->what.asks.pvUserConnectData = (void *)data;
	one->what.asks.dwUserConnectDataSize = size;
	one->what.asks.pAddressPlayer = address_of(&from->there);
	one->what.asks.pAddressDevice = address_of(&self->here);
	one->line = from;
	one->after = after_question;
	at->asks = one;
	tell(self, one);
}

/* The newcomer has the table: the others may call it. */
void hear_thanks(session *self, line *from)
{
	link *const at = from->context;
	letter made;
	if (!is_hosting(self) || at->welcomed)
		return;
	at->welcomed = TRUE;
	at->player->flags = (at->player->flags & ~ENTRY_CONNECTING) | ENTRY_AVAILABLE;
	tell_player(self, at->player);
	if (self->role != IS_PEER)
		return;
	start_letter(&made, CALL_PLAYER);
	put_number(&made, at->id);
	put_number(&made, self->version + 1);
	put_number(&made, 0);
	issue(self, &made);
}
