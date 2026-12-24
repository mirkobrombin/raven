/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dplayx component: what the machines of a session tell each other, by section 3 of [MC-DPL4CS]. */
#include "dplay_session.h"

enum { PING_EVERY = 35000, PINGS_LEFT_OUT = 8, WAIT_FOR_KNOWN = 15000, WAIT_FOR_AWAITED = 60000, WAIT_FOR_PIECES = 15000, YOUNG = 40000 };
enum { DATAGRAM_PIECE = 1400, STREAM_PIECE = 64000, LARGEST_PARCEL = 64 << 20 };

/* A whole message is no piece of one, and a message that is passed on asks for nothing of the kind. */
static BOOL holds_piece(const void *bytes, DWORD size)
{
	const received what = {bytes, size};
	const WORD command = (WORD)number(&what, 4);
	return number(&what, 0) == SIGNATURE && (command == PIECE || command == SURE_PIECE);
}

static BOOL holds_forward(const void *bytes, DWORD size)
{
	const received what = {bytes, size};
	const WORD command = (WORD)number(&what, 4);
	return number(&what, 0) == SIGNATURE && (command == FORWARD || command == FORWARD_SURELY || command == FORWARDED);
}

/* ---- long messages ---- */

static void put_piece(letter *self, const parcel *whole, DWORD index, DWORD piece, WORD command)
{
	const DWORD at = index * piece, size = min(piece, whole->size - at);
	start_letter(self, command);
	put(self, &whole->id, sizeof whole->id);
	put_number(self, index);
	put_number(self, size);
	put_number(self, at);
	put_number(self, whole->count);
	put_number(self, whole->size);
	put_number(self, 48);
	put(self, whole->bytes + at, size);
}

static void free_parcel(parcel *self)
{
	give_back(self->bytes);
	give_back(self->seen);
	give_back(self);
}

static void drop_parcel(parcel **link)
{
	parcel *const one = *link;
	*link = one->next;
	free_parcel(one);
}

void clear_parcels(session *self)
{
	while (self->parcels)
		drop_parcel(&self->parcels);
	while (self->arriving)
		drop_parcel(&self->arriving);
}

/* A sure one goes piece by piece, the next when the last one arrived; the others go at once. */
static HRESULT send_parcel(session *self, const letter *what, const SOCKADDR_IN *to, BOOL surely)
{
	const DWORD piece = surely ? STREAM_PIECE : DATAGRAM_PIECE;
	parcel **last, *const made = make_room(sizeof *made);
	HRESULT status = DPERR_OUTOFMEMORY;
	letter first;
	if (!made || !(made->bytes = copy_bytes(what->bytes + HEAD, what->size - HEAD))) {
		give_back(made);
		return status;
	}
	CoCreateGuid(&made->id);
	made->place = *to;
	made->size = what->size - HEAD;
	made->count = (made->size + piece - 1) / piece;
	if (surely) {
		for (last = &self->parcels; *last; last = &(*last)->next)
			;
		*last = made;
		put_piece(&first, made, 0, piece, SURE_PIECE);
		return send_letter(self, &first, to, TRUE);
	}
	for (status = DP_OK; made->index < made->count && SUCCEEDED(status); ++made->index) {
		put_piece(&first, made, made->index, piece, PIECE);
		status = send_letter(self, &first, to, FALSE);
	}
	free_parcel(made);
	return status;
}

static void hear_kept(session *self, const received *what)
{
	parcel **link;
	letter next;
	if (!part(what, 8, sizeof(GUID)))
		return;
	for (link = &self->parcels; *link && !same(&(*link)->id, (const GUID *)(what->bytes + 8)); link = &(*link)->next)
		;
	if (!*link || number(what, 24) != (*link)->index)
		return;
	if (++(*link)->index == (*link)->count) {
		drop_parcel(link);
		return;
	}
	put_piece(&next, *link, (*link)->index, STREAM_PIECE, SURE_PIECE);
	send_letter(self, &next, &(*link)->place, TRUE);
}

static void hear_piece(session *self, const received *what, BOOL surely)
{
	const DWORD index = number(what, 24), size = number(what, 28), at = number(what, 32), count = number(what, 36), whole = number(what, 40);
	const void *const bytes = part(what, number(what, 44), size);
	parcel **link, *one;
	SOCKADDR_IN from;
	DWORD skip;
	if (!bytes || !size || index >= count || count > whole || whole > LARGEST_PARCEL || size > whole || at > whole - size)
		return;
	for (link = &self->arriving; *link && !same(&(*link)->id, (const GUID *)(what->bytes + 8)); link = &(*link)->next)
		;
	if (!(one = *link)) {
		if (!(one = make_room(sizeof *one)))
			return;
		memcpy(&one->id, what->bytes + 8, sizeof one->id);
		one->bytes = make_room(whole);
		one->seen = make_room(count);
		one->size = whole;
		one->count = count;
		one->place = what->from;
		*link = one;
		if (!one->bytes || !one->seen) {
			drop_parcel(link);
			return;
		}
	}
	if (one->size != whole || one->count != count)
		return;
	if (surely) {
		letter kept;
		start_letter(&kept, PIECE_KEPT);
		put(&kept, &one->id, sizeof one->id);
		put_number(&kept, index);
		send_letter(self, &kept, &what->from, TRUE);
	}
	one->last = GetTickCount();
	if (!one->seen[index]) {
		one->seen[index] = 1;
		memcpy(one->bytes + at, bytes, size);
		++one->index;
	}
	if (one->index < one->count)
		return;
	/* A whole message is heard like any other; the head may have come along. */
	*link = one->next;
	from = one->place;
	skip = one->size >= HEAD + 8 && !memcmp(one->bytes + HEAD, "play", 4) && (*(const DWORD *)one->bytes & LARGEST_MESSAGE) == one->size ? HEAD : 0;
	if (!holds_piece(one->bytes + skip, one->size - skip))
		hear(self, one->bytes + skip, one->size - skip, &from);
	free_parcel(one);
}

/* ---- sending ---- */

static HRESULT post(session *self, const letter *what, const SOCKADDR_IN *to, BOOL surely)
{
	if (what->failed)
		return DPERR_OUTOFMEMORY;
	if (what->size > (surely ? LARGEST_MESSAGE : LARGEST_DATAGRAM))
		return send_parcel(self, what, to, surely);
	return send_bytes(self, to, what->bytes, what->size, surely);
}

HRESULT send_letter(session *self, letter *what, const SOCKADDR_IN *to, BOOL surely)
{
	const HRESULT status = post(self, what, to, surely);
	give_back(what->bytes);
	what->bytes = NULL;
	return status;
}

HRESULT send_to_member(session *self, letter *what, const member *to, BOOL surely) { return send_letter(self, what, &to->places[!surely], surely); }

static BOOL is_far_machine(const member *one) { return !one->group && !one->awaited && (one->flags & (IS_SYSTEM | IS_LOCAL)) == IS_SYSTEM; }

/* Whether the host has to pass on what this machine says to others. */
static BOOL through_host(const session *self) { return (self->about.dwFlags & DPSESSION_MULTICASTSERVER) && !self->hosting; }

/* Asks the host to pass a message on to a group. */
static HRESULT send_through_host(session *self, const letter *what, DWORD group, DWORD from, BOOL surely)
{
	const member *const host = member_of(self, self->host);
	letter outer;
	if (!host || what->failed)
		return host ? DPERR_OUTOFMEMORY : DPERR_NOCONNECTION;
	start_letter(&outer, surely ? FORWARD_SURELY : FORWARD);
	put_number(&outer, group);
	put_number(&outer, from);
	put_number(&outer, 20);
	put(&outer, what->bytes + HEAD, what->size - HEAD);
	return send_to_member(self, &outer, host, surely);
}

HRESULT send_to_all(session *self, letter *what)
{
	HRESULT status = DP_OK;
	const member *one;
	if (what->failed)
		status = DPERR_OUTOFMEMORY;
	else if (through_host(self))
		status = send_through_host(self, what, 0, self->own, TRUE);
	else
		for (one = self->members; one; one = one->next)
			if (is_far_machine(one))
				post(self, what, one->places, TRUE);
	give_back(what->bytes);
	what->bytes = NULL;
	return status;
}

/* ---- the messages of players ---- */

static void put_message(session *self, letter *what, DWORD from, DWORD to, const void *bytes, DWORD size, BOOL surely, WORD command)
{
	const BOOL named = !(self->about.dwFlags & DPSESSION_NOMESSAGEID);
	if (command == CHAT) {
		start_letter(what, CHAT);
		put_number(what, from);
		put_number(what, to);
		put_number(what, surely ? DPSEND_GUARANTEED : 0);
		put_number(what, size ? 24 : 0);
		put(what, bytes, size);
		return;
	}
	/* What would look like a message of the system goes inside of one. */
	if (command == WRAPPED || (named ? from : size >= 4 ? *(const DWORD UNALIGNED *)bytes : 0) == SIGNATURE)
		start_letter(what, WRAPPED);
	else
		start_letter(what, 0);
	if (named) {
		put_number(what, from);
		put_number(what, to);
	}
	put(what, bytes, size);
}

/* Gives a message to the players of this machine it is for. */
static void hand_over(session *self, DWORD from, DWORD to, const void *bytes, DWORD size, DWORD flags, WORD command)
{
	envelope message = {.from = from, .data = {{(BYTE *)bytes, size}}};
	const member *const group = to ? group_of(self, to) : NULL;
	member *one, *next;
	if (command == CHAT)
		message = (envelope){.kind = DPSYS_CHAT, .id = from, .other = to, .type = group || !to, .flags = flags, .names = {(WCHAR *)bytes}};
	for (one = self->members; one; one = next) {
		next = one->next;
		if (one->group || (one->flags & (IS_LOCAL | IS_SYSTEM)) != IS_LOCAL || (one->id == from && to != from))
			continue;
		if (!to || one->id == to || (group && has_id(&group->players, one->id)))
			deliver(self, &message, one->id);
	}
}

HRESULT send_to_group(session *self, DWORD group, DWORD from, const void *bytes, DWORD size, BOOL surely, WORD command)
{
	const member *const to = group ? member_of(self, group) : NULL;
	HRESULT status = DP_OK, one_status;
	id_list told = {0};
	const member *one;
	letter what;
	hand_over(self, from, group, bytes, size, surely ? DPSEND_GUARANTEED : 0, command);
	if ((!to || to->group) && through_host(self)) {
		put_message(self, &what, from, group, bytes, size, surely, command ? command : WRAPPED);
		status = send_through_host(self, &what, group, from, surely);
		give_back(what.bytes);
		return status;
	}
	for (one = self->members; one; one = one->next) {
		if (one->group || one->awaited || (one->flags & (IS_LOCAL | IS_SYSTEM)))
			continue;
		if (to && one != to && !(to->group && has_id(&to->players, one->id)))
			continue;
		/* A message without names goes to all players of a machine, and only once. */
		if ((self->about.dwFlags & DPSESSION_NOMESSAGEID) && !command && !add_id(&told, one->machine))
			continue;
		put_message(self, &what, from, one->id, bytes, size, surely, command);
		if (FAILED(one_status = send_to_member(self, &what, one, surely)))
			status = one_status;
	}
	give_back(told.ids);
	return status;
}

static void hear_player(session *self, const received *what, DWORD at)
{
	member *speaker;
	DWORD from = DPID_UNKNOWN, to = 0;
	if (!self->open || self->lost)
		return;
	if (!(self->about.dwFlags & DPSESSION_NOMESSAGEID)) {
		if (!part(what, at, 8))
			return;
		from = number(what, at);
		to = number(what, at + 4);
		at += 8;
	}
	if ((speaker = member_of(self, from)) && (speaker = member_of(self, speaker->machine)))
		speaker->talks = TRUE;
	if (what->size > at)
		hand_over(self, from, to, what->bytes + at, what->size - at, 0, 0);
}

/* ---- machines that come and go ---- */

static void lose_session(session *self)
{
	const envelope message = {.kind = DPSYS_SESSIONLOST};
	member *one;
	if (self->lost || !self->open)
		return;
	for (one = self->members; one;)
		if (is_far_machine(one)) {
			drop_machine(self, one->id);
			one = self->members;
		} else
			one = one->next;
	self->lost = TRUE;
	WakeAllConditionVariable(&self->host_known);
	notify(self, &message, 0);
}

void become_host(session *self)
{
	const envelope message = {.kind = DPSYS_HOST};
	member *const own = member_of(self, self->own), *one;
	SOCKADDR_IN places[2];
	letter what;
	if (!own || self->hosting)
		return;
	self->hosting = TRUE;
	self->host = self->own;
	own->flags |= IS_HOST;
	WakeAllConditionVariable(&self->host_known);
	listen_as_host(self);
	own_places(self, places);
	for (one = self->members; one; one = one->next)
		if (is_far_machine(one)) {
			start_letter(&what, I_AM_HOST);
			put_number(&what, one->id);
			put_number(&what, self->own);
			put_number(&what, own->flags & ~IS_LOCAL);
			put_number(&what, sizeof places);
			put(&what, places, sizeof places);
			send_to_member(self, &what, one, TRUE);
		}
	notify(self, &message, 0);
}

/* The machine whose system player has the lowest ID becomes the host when the last one left. */
static void elect(session *self)
{
	const member *one, *lowest = NULL;
	if (!(self->about.dwFlags & DPSESSION_MIGRATEHOST)) {
		lose_session(self);
		return;
	}
	for (one = self->members; one; one = one->next)
		if (!one->group && !one->awaited && (one->flags & IS_SYSTEM) && (!lowest || one->id < lowest->id))
			lowest = one;
	if (lowest && lowest->id == self->own)
		become_host(self);
}

/* The others learn who comes next only when the machine itself did not say so. */
static void lose_machine(session *self, DWORD id, BOOL silent)
{
	const member *one;
	joiner **link = &self->joiners;
	letter what;
	if (id == self->own)
		return;
	if (silent && self->hosting)
		for (one = self->members; one; one = one->next)
			if (one->machine == id) {
				start_letter(&what, one->group ? GROUP_GONE : PLAYER_GONE);
				put_number(&what, 0);
				put_number(&what, one->group ? 0 : one->id);
				put_number(&what, one->group ? one->id : 0);
				put_number(&what, 0);
				put_number(&what, 0);
				send_to_all(self, &what);
			}
	drop_machine(self, id);
	while (*link)
		if ((*link)->id == id) {
			joiner *const gone = *link;
			*link = gone->next;
			give_back(gone);
		} else {
			/* It will not say any more that it knows the others that join. */
			if ((*link)->missing)
				--(*link)->missing;
			link = &(*link)->next;
		}
	if (id == self->host)
		self->host = 0;
	if (!self->host)
		elect(self);
}

member *machine_at(session *self, const SOCKADDR_IN *place)
{
	member *one;
	for (one = self->members; one; one = one->next)
		if (is_far_machine(one) && one->places[0].sin_addr.s_addr == place->sin_addr.s_addr && one->places[0].sin_port == place->sin_port)
			return one;
	return NULL;
}

void lose_place(session *self, const SOCKADDR_IN *place)
{
	const member *const one = machine_at(self, place);
	parcel **link = &self->parcels;
	if (self->expects && self->asked.sin_addr.s_addr == place->sin_addr.s_addr && self->asked.sin_port == place->sin_port)
		answer_question(self, DPERR_NOCONNECTION);
	while (*link)
		if ((*link)->place.sin_addr.s_addr == place->sin_addr.s_addr && (*link)->place.sin_port == place->sin_port)
			drop_parcel(link);
		else
			link = &(*link)->next;
	if (one)
		lose_machine(self, one->id, TRUE);
}

void answer_question(session *self, HRESULT result)
{
	self->expects = 0;
	self->result = result;
	SetEvent(self->answered);
}

/* ---- hearing: sessions ---- */

static void hear_found(session *self, const received *what)
{
	DPSESSIONDESC2 about;
	found_session *one;
	if (!read_about(what, 8, &about))
		return;
	for (one = self->found; one && !same(&one->about.guidInstance, &about.guidInstance); one = one->next)
		;
	if (!one) {
		if (!(one = make_room(sizeof *one)))
			return;
		one->next = self->found;
		self->found = one;
	}
	give_back(one->name);
	one->about = about;
	one->name = text_at(what, number(what, 88));
	one->host = what->from;
	one->heard = GetTickCount();
}

static BOOL same_password(const WCHAR *left, const WCHAR *right) { return !lstrcmpW(left ? left : L"", right ? right : L""); }

static BOOL is_full(session *self) { return self->about.dwMaxPlayers && count_players(self) >= self->about.dwMaxPlayers; }

static void hear_look(session *self, const received *what)
{
	const DWORD flags = number(what, 28), about = self->about.dwFlags;
	WCHAR *password;
	BOOL known;
	letter reply;
	if (!self->hosting || !part(what, 8, 24))
		return;
	if (!same((const GUID *)(what->bytes + 8), &GUID_NULL) && !same((const GUID *)(what->bytes + 8), &self->about.guidApplication))
		return;
	if (!(flags & DPENUMSESSIONS_ALL) && (is_full(self) || (about & (DPSESSION_JOINDISABLED | DPSESSION_NEWPLAYERSDISABLED))))
		return;
	password = text_at(what, number(what, 24));
	known = same_password(password, self->password);
	give_back(password);
	if (!known && ((about & DPSESSION_PRIVATE) || (self->password && !(flags & DPENUMSESSIONS_PASSWORDREQUIRED))))
		return;
	start_letter(&reply, SESSIONS_REPLY);
	put_about(&reply, self);
	put_number(&reply, self->name ? 92 : 0);
	put_text(&reply, self->name);
	send_letter(self, &reply, &what->from, TRUE);
}

/* ---- hearing: who joins ---- */

static void hear_wish(session *self, const received *what, BOOL group)
{
	const BOOL system = !group && (number(what, 8) & IS_SYSTEM);
	const DWORD closed = system ? DPSESSION_JOINDISABLED : DPSESSION_NEWPLAYERSDISABLED;
	const BOOL refused = !group && (is_full(self) || (self->about.dwFlags & closed));
	const DWORD id = refused || !self->hosting ? 0 : fresh_id(self);
	member *const one = id ? add_member(self, id, group) : NULL;
	const BYTE no_security[24] = {0};
	letter reply;
	if (!self->hosting)
		return;
	if (one) {
		one->awaited = TRUE;
		one->flags = system ? IS_SYSTEM : 0;
		one->places[0] = what->from;
	}
	start_letter(&reply, ID_REPLY);
	put_number(&reply, one ? id : 0);
	put(&reply, no_security, sizeof no_security);
	put_number(&reply, 0);
	put_number(&reply, 0);
	put_number(&reply, one ? DP_OK : refused ? DPERR_NONEWPLAYERS : DPERR_OUTOFMEMORY);
	send_letter(self, &reply, &what->from, TRUE);
}

/* Puts a player in that came in a message; it replaces the one whose ID was given away. */
static member *install(session *self, member *one)
{
	member **link;
	for (link = &self->members; *link && (*link)->id != one->id; link = &(*link)->next)
		;
	if (one->id <= DPID_ALLPLAYERS || (*link && !(*link)->awaited)) {
		free_member(one);
		return NULL;
	}
	if (*link) {
		member *const old = *link;
		*link = old->next;
		free_member(old);
	}
	for (link = &self->members; *link; link = &(*link)->next)
		;
	if (one->id == DPID_SERVERPLAYER)
		one->shown |= DPPLAYER_SERVERPLAYER;
	one->owner = one->group ? one->machine : 0;
	return *link = one;
}

static void send_roster(session *self, const joiner *to)
{
	letter reply;
	put_roster(&reply, self, to->id);
	send_letter(self, &reply, &to->place, TRUE);
}

static void hear_join(session *self, const received *what)
{
	DWORD at = number(what, 20);
	WCHAR *const password = text_at(what, number(what, 24));
	const BOOL known = !self->password || same_password(password, self->password);
	const member *one;
	member *made;
	letter told;
	joiner *entry;
	give_back(password);
	if (!self->hosting)
		return;
	if (!known) {
		if ((one = member_of(self, number(what, 12))) && one->awaited)
			drop_member(self, one->id);
		start_letter(&told, JOIN_REFUSED);
		put_number(&told, DPERR_INVALIDPASSWORD);
		send_letter(self, &told, &what->from, TRUE);
		return;
	}
	if (!(made = read_member(what, &at, FALSE)))
		return;
	made->flags = IS_SYSTEM | IN_GROUP;
	made->machine = made->id;
	if (!made->places[0].sin_port)
		made->places[0] = what->from;
	if (!made->places[1].sin_port)
		made->places[1] = made->places[0];
	if (!(made = install(self, made)) || !(entry = make_room(sizeof *entry)))
		return;
	entry->id = made->id;
	entry->place = what->from;
	entry->deadline = GetTickCount() + WAIT_FOR_KNOWN;
	if (!(self->about.dwFlags & DPSESSION_CLIENTSERVER))
		for (one = self->members; one; one = one->next)
			if (is_far_machine(one) && one != made) {
				start_letter(&told, NEW_MACHINE);
				put_number(&told, one->id);
				put_number(&told, made->id);
				put_number(&told, 0);
				put_number(&told, 28);
				put_number(&told, 0);
				put_member(&told, self, made);
				if (SUCCEEDED(send_to_member(self, &told, one, TRUE)))
					++entry->missing;
			}
	entry->next = self->joiners;
	self->joiners = entry;
	keep_time(self);
}

static void hear_known(session *self, const received *what)
{
	joiner *one;
	for (one = self->joiners; one; one = one->next)
		if (one->id == number(what, 8) && one->missing)
			--one->missing;
	keep_time(self);
}

static void hear_machine(session *self, const received *what)
{
	DWORD at = number(what, 20), id;
	member *made = read_member(what, &at, FALSE);
	letter known;
	if (!made)
		return;
	id = made->id;
	made->flags |= IS_SYSTEM;
	made->machine = id;
	install(self, made);
	start_letter(&known, MACHINE_KNOWN);
	put_number(&known, id);
	send_letter(self, &known, &what->from, TRUE);
}

static void hear_roster(session *self, const received *what, BOOL full)
{
	const DWORD counts[3] = {number(what, 8), number(what, 12), full ? 0 : number(what, 20)};
	DWORD at = number(what, 16), kind, index;
	DPSESSIONDESC2 about;
	if (self->expects != ROSTER)
		return;
	if (!read_about(what, number(what, 24), &about)) {
		answer_question(self, DPERR_GENERIC);
		return;
	}
	if (!self->visiting) {
		self->about = about;
		give_back(self->name);
		self->name = text_at(what, number(what, 28));
	}
	for (kind = 0; kind < 3; ++kind)
		for (index = 0; index < counts[kind]; ++index) {
			member *const one = full ? read_member(what, &at, kind > 0) : read_brief(what, &at, kind > 0), *old;
			if (!one)
				goto done;
			if (kind == 2) {
				if ((old = group_of(self, one->id))) {
					give_back(old->shortcuts.ids);
					old->shortcuts = one->shortcuts;
					one->shortcuts = (id_list){0};
				}
				free_member(one);
			} else if (self->visiting) {
				member **last;
				for (last = &self->visited; *last; last = &(*last)->next)
					;
				*last = one;
			} else if ((one->flags & (IS_SYSTEM | IS_HOST)) == (IS_SYSTEM | IS_HOST)) {
				self->host = one->id;
				install(self, one);
			} else
				install(self, one);
		}
done:
	answer_question(self, DP_OK);
}

/* ---- hearing: players and groups ---- */

static void hear_new(session *self, const received *what, BOOL group, BOOL asks)
{
	DWORD at = number(what, 20);
	member *made = read_member(what, &at, group), *one, *machine;
	const BOOL system = made && (made->flags & IS_SYSTEM);
	letter told;
	if (!made || !(made = install(self, made)))
		return;
	machine = member_of(self, made->machine);
	/* The players of a machine share its places, whoever passed the message on. */
	if (!group && machine)
		memcpy(made->places, machine->places, sizeof made->places);
	tell_created(self, made);
	/* Two players may be made while their machines do not know each other yet, so the young ones are told again. */
	if (!asks || group || system || self->hosting || !machine || (number(what, 4) >> 16) < 13)
		return;
	for (one = self->members; one; one = one->next)
		if (!one->group && (one->flags & (IS_LOCAL | IS_SYSTEM)) == IS_LOCAL && GetTickCount() - one->born < YOUNG) {
			start_letter(&told, STILL_THERE);
			put_number(&told, 0);
			put_number(&told, one->id);
			put_number(&told, 0);
			put_number(&told, 28);
			put_number(&told, 0);
			put_member(&told, self, one);
			put(&told, "\0\0\0\0\0", 6);
			send_to_member(self, &told, machine, TRUE);
		}
}

static void hear_gone(session *self, DWORD id, const SOCKADDR_IN *from)
{
	const member *const one = member_of(self, id), *const speaker = machine_at(self, from);
	/* Only the host takes a player of this machine out. */
	if (!one || ((one->flags & IS_LOCAL) && (!speaker || speaker->id != self->host)))
		return;
	if (id == self->own)
		lose_session(self);
	else if (one->flags & IS_SYSTEM)
		lose_machine(self, id, FALSE);
	else
		drop_member(self, id);
}

static void hear_group_change(session *self, DWORD group, DWORD id, BOOL groups, BOOL add)
{
	const envelope message = {.kind = groups ? add ? DPSYS_ADDGROUPTOGROUP : DPSYS_DELETEGROUPFROMGROUP : add ? DPSYS_ADDPLAYERTOGROUP :
		DPSYS_DELETEPLAYERFROMGROUP, .id = group, .other = id};
	member *const into = group_of(self, group), *const one = groups ? group_of(self, id) : player_of(self, id);
	id_list *const list = into ? groups ? &into->shortcuts : &into->players : NULL;
	if (!list || !one || !(add ? add_id(list, id) : remove_id(list, id)))
		return;
	one->flags |= IN_GROUP;
	notify(self, &message, 0);
}

static void hear_data(session *self, const received *what, BOOL group)
{
	const DWORD id = number(what, 12), size = number(what, 16);
	const void *const bytes = part(what, number(what, 20), size);
	member *const one = group ? group_of(self, id) : player_of(self, id);
	const envelope message = {.kind = DPSYS_SETPLAYERORGROUPDATA, .type = group ? DPPLAYERTYPE_GROUP : DPPLAYERTYPE_PLAYER, .id = id,
		.data = {{(BYTE *)bytes, bytes ? size : 0}}};
	if (!one || (size && !bytes) || FAILED(set_blob(one->data, bytes, size)))
		return;
	notify(self, &message, id);
}

static void hear_name(session *self, const received *what, BOOL group)
{
	const DWORD id = number(what, 12);
	member *const one = group ? group_of(self, id) : player_of(self, id);
	envelope message = {.kind = DPSYS_SETPLAYERORGROUPNAME, .type = group ? DPPLAYERTYPE_GROUP : DPPLAYERTYPE_PLAYER, .id = id};
	if (!one)
		return;
	give_back(one->names[0]);
	give_back(one->names[1]);
	one->names[0] = message.names[0] = text_at(what, number(what, 16));
	one->names[1] = message.names[1] = text_at(what, number(what, 20));
	notify(self, &message, id);
}

static void hear_change(session *self, const received *what)
{
	envelope message = {.kind = DPSYS_SETSESSIONDESC};
	DPSESSIONDESC2 about;
	if (!read_about(what, 20, &about))
		return;
	self->about = about;
	give_back(self->name);
	give_back(self->password);
	self->name = text_at(what, number(what, 12));
	self->password = text_at(what, number(what, 16));
	message.about = about;
	message.names[0] = self->name;
	message.names[1] = self->password;
	notify(self, &message, 0);
}

/* ---- hearing: the rest ---- */

static void hear_host(session *self, const received *what)
{
	const DWORD id = number(what, 12), size = number(what, 20);
	member *const one = member_of(self, id);
	if (!one || !(one->flags & IS_SYSTEM) || id == self->own)
		return;
	if (self->host && self->host != id && !self->hosting)
		drop_machine(self, self->host);
	self->host = id;
	WakeAllConditionVariable(&self->host_known);
	one->flags |= IS_HOST;
	if (size >= sizeof one->places && part(what, 24, size)) {
		memcpy(one->places, what->bytes + 24, sizeof one->places);
		one->places[0].sin_addr = one->places[1].sin_addr = what->from.sin_addr;
	}
}

static void hear_forward(session *self, const received *what, BOOL surely)
{
	const DWORD to = number(what, 8), from = number(what, 12), at = number(what, 16);
	const member *const group = to ? group_of(self, to) : NULL, *const speaker = member_of(self, from);
	const member *one, *player;
	letter copy;
	if (!self->hosting || !speaker || (to && !group) || !at || at >= what->size || holds_forward(what->bytes + at, what->size - at))
		return;
	for (one = self->members; one; one = one->next) {
		BOOL wanted = !to;
		if (!is_far_machine(one) || one->id == speaker->machine)
			continue;
		for (player = self->members; player && !wanted; player = player->next)
			wanted = player->machine == one->id && has_id(&group->players, player->id);
		if (!wanted)
			continue;
		start_letter(&copy, 0);
		put(&copy, what->bytes + at, what->size - at);
		send_to_member(self, &copy, one, surely);
	}
	hear(self, what->bytes + at, what->size - at, &what->from);
}

static void hear_ping(session *self, const received *what, BOOL answer)
{
	member *const one = member_of(self, number(what, 8)), *const machine = one ? member_of(self, one->machine) : NULL;
	letter reply;
	if (!machine || !is_far_machine(machine)) {
		if (self->hosting && !(one && (one->flags & IS_LOCAL))) {
			start_letter(&reply, YOU_ARE_DEAD);
			send_letter(self, &reply, &what->from, TRUE);
		}
		return;
	}
	machine->talks = TRUE;
	machine->pings = 0;
	if (answer)
		return;
	start_letter(&reply, PONG);
	put_number(&reply, self->own);
	put_number(&reply, number(what, 12));
	send_to_member(self, &reply, machine, FALSE);
}

static void hear_chat(session *self, const received *what)
{
	WCHAR *const text = text_at(what, number(what, 20));
	hand_over(self, number(what, 8), number(what, 12), text, 0, number(what, 16) & DPSEND_GUARANTEED, CHAT);
	give_back(text);
}

void hear(session *self, const BYTE *bytes, DWORD size, const SOCKADDR_IN *from)
{
	const received what = {bytes, size, *from};
	const WORD command = (WORD)number(&what, 4);
	if (number(&what, 0) != SIGNATURE || size < 8) {
		hear_player(self, &what, 0);
		return;
	}
	switch (command) {
	case SESSIONS_REPLY: hear_found(self, &what); return;
	case FIND_SESSIONS: hear_look(self, &what); return;
	case ID_REPLY:
		if (self->expects == ID_REPLY) {
			self->answer = number(&what, 8);
			answer_question(self, (HRESULT)number(&what, 44));
		}
		return;
	case JOIN_REFUSED:
		if (self->expects == ROSTER)
			answer_question(self, (HRESULT)number(&what, 8));
		return;
	case ROSTER: case PLAYERS_REPLY: hear_roster(self, &what, command == PLAYERS_REPLY); return;
	case SURE_PIECE: case PIECE: hear_piece(self, &what, command == SURE_PIECE); return;
	case PIECE_KEPT: hear_kept(self, &what); return;
	}
	if (!self->open || self->lost)
		return;
	switch (command) {
	case LIST_PLAYERS:
		if (self->hosting) {
			const joiner to = {.place = *from};
			send_roster(self, &to);
		}
		break;
	case WANTS_PLAYER: case WANTS_GROUP: hear_wish(self, &what, command == WANTS_GROUP); break;
	case JOIN: hear_join(self, &what); break;
	case NEW_MACHINE: hear_machine(self, &what); break;
	case MACHINE_KNOWN: hear_known(self, &what); break;
	case NEW_PLAYER: case STILL_THERE: hear_new(self, &what, FALSE, command == NEW_PLAYER); break;
	case NEW_GROUP: hear_new(self, &what, TRUE, FALSE); break;
	case PLAYER_GONE: hear_gone(self, number(&what, 12), from); break;
	case GROUP_GONE: hear_gone(self, number(&what, 16), from); break;
	case PLAYER_IN_GROUP: case PLAYER_OUT_OF_GROUP:
		hear_group_change(self, number(&what, 16), number(&what, 12), FALSE, command == PLAYER_IN_GROUP);
		break;
	case GROUP_IN_GROUP: case GROUP_OUT_OF_GROUP:
		hear_group_change(self, number(&what, 16), number(&what, 12), TRUE, command == GROUP_IN_GROUP);
		break;
	case PLAYER_DATA: case GROUP_DATA: hear_data(self, &what, command == GROUP_DATA); break;
	case PLAYER_RENAMED: case GROUP_RENAMED: hear_name(self, &what, command == GROUP_RENAMED); break;
	case SESSION_CHANGED: hear_change(self, &what); break;
	case PING: case PONG: hear_ping(self, &what, command == PONG); break;
	case YOU_ARE_DEAD:
		if (!self->hosting)
			lose_session(self);
		break;
	case WRAPPED: hear_player(self, &what, 8); break;
	case CHAT: hear_chat(self, &what); break;
	case FORWARD: case FORWARD_SURELY: hear_forward(self, &what, command == FORWARD_SURELY); break;
	case FORWARDED: {
		const DWORD at = number(&what, 16);
		if (at > 16 && at < size && !holds_forward(bytes + at, size - at))
			hear(self, bytes + at, size - at, from);
		break;
	}
	case I_AM_HOST: hear_host(self, &what); break;
	}
}

/* ---- time ---- */

void look_for_sessions(session *self)
{
	SOCKADDR_IN to = {AF_INET, htons(PORT_OF_HOSTS)};
	letter what;
	DWORD at;
	if (!*self->place)
		to.sin_addr.s_addr = INADDR_BROADCAST;
	else if (FAILED(resolve(self->place, &to)))
		return;
	to.sin_port = htons(PORT_OF_HOSTS);
	start_letter(&what, FIND_SESSIONS);
	put(&what, &self->looked_for, sizeof self->looked_for);
	at = put_number(&what, 0);
	put_number(&what, self->look_flags);
	set_number(&what, at, put_text(&what, self->look_password));
	send_letter(self, &what, &to, FALSE);
	self->look_last = GetTickCount();
}

static void ping_machines(session *self)
{
	member *one;
	letter what;
	self->last_ping = GetTickCount();
	for (one = self->members; one; one = one->next) {
		const BOOL watched = is_far_machine(one) && (self->hosting || !self->host || one->id == self->host);
		if (watched && !one->talks) {
			++one->pings;
			start_letter(&what, PING);
			put_number(&what, self->own);
			put_number(&what, GetTickCount());
			send_to_member(self, &what, one, FALSE);
		}
		one->talks = FALSE;
	}
	for (one = self->members; one;)
		if (one->pings > PINGS_LEFT_OUT) {
			lose_machine(self, one->id, TRUE);
			one = self->members;
		} else
			one = one->next;
}

static DWORD sooner(DWORD left, DWORD now, DWORD since, DWORD after)
{
	const DWORD gone = now - since;
	return min(left, gone >= after ? 0 : after - gone);
}

DWORD keep_time(session *self)
{
	const DWORD now = GetTickCount();
	joiner **waits = &self->joiners;
	parcel **piece = &self->arriving;
	member *one = self->members;
	DWORD left = INFINITE;
	while (*waits)
		if (!(*waits)->missing || (LONG)(now - (*waits)->deadline) >= 0) {
			joiner *const ready = *waits;
			*waits = ready->next;
			send_roster(self, ready);
			give_back(ready);
		} else {
			left = min(left, (*waits)->deadline - now);
			waits = &(*waits)->next;
		}
	while (*piece)
		if (now - (*piece)->last >= WAIT_FOR_PIECES)
			drop_parcel(piece);
		else {
			left = sooner(left, now, (*piece)->last, WAIT_FOR_PIECES);
			piece = &(*piece)->next;
		}
	while (one) {
		member *const next = one->next;
		if (one->awaited && now - one->born >= WAIT_FOR_AWAITED)
			drop_member(self, one->id);
		else if (one->awaited)
			left = sooner(left, now, one->born, WAIT_FOR_AWAITED);
		one = next;
	}
	if (self->looking) {
		if (now - self->look_last >= self->look_every)
			look_for_sessions(self);
		left = sooner(left, GetTickCount(), self->look_last, self->look_every);
	}
	if (self->open && !self->lost && ((self->about.dwFlags & DPSESSION_KEEPALIVE) || !self->host)) {
		if (now - self->last_ping >= PING_EVERY)
			ping_machines(self);
		left = sooner(left, GetTickCount(), self->last_ping, PING_EVERY);
	}
	return left;
}
