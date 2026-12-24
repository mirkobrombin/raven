/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dplayx component: the memory a lobby and a game share. */
#include "lobby.h"

/* ---- a connection as one block ---- */

packed_way *pack_way(const DPLCONNECTION *how, BOOL narrow)
{
	WCHAR *const texts[4] = {how->lpSessionDesc ? widen(how->lpSessionDesc->lpszSessionName, narrow) : NULL,
		how->lpSessionDesc ? widen(how->lpSessionDesc->lpszPassword, narrow) : NULL, how->lpPlayerName ? widen(how->lpPlayerName->lpszShortName, narrow) : NULL,
		how->lpPlayerName ? widen(how->lpPlayerName->lpszLongName, narrow) : NULL};
	DWORD places[4] = {0}, size = sizeof(packed_way), index;
	packed_way *made;
	for (index = 0; index < 4; ++index)
		if (texts[index]) {
			places[index] = size;
			size += (lstrlenW(texts[index]) + 1) * sizeof(WCHAR);
		}
	if ((made = make_room(size + how->dwAddressSize))) {
		if (how->lpSessionDesc) {
			const DPSESSIONDESC2 *const about = how->lpSessionDesc;
			made->session_flags = about->dwFlags;
			made->most_players = about->dwMaxPlayers;
			made->players = about->dwCurrentPlayers;
			made->reserved[0] = about->dwReserved1;
			made->reserved[1] = about->dwReserved2;
			made->user[0] = about->dwUser1;
			made->user[1] = about->dwUser2;
			made->user[2] = about->dwUser3;
			made->user[3] = about->dwUser4;
			made->instance = about->guidInstance;
			made->application = about->guidApplication;
		}
		made->flags = how->dwFlags;
		made->provider = how->guidSP;
		made->has_player = how->lpPlayerName != NULL;
		made->session_name = places[0];
		made->password = places[1];
		made->brief = places[2];
		made->formal = places[3];
		for (index = 0; index < 4; ++index)
			if (texts[index])
				lstrcpyW((WCHAR *)((BYTE *)made + places[index]), texts[index]);
		if (how->lpAddress && how->dwAddressSize) {
			made->address = size;
			made->address_size = how->dwAddressSize;
			memcpy((BYTE *)made + size, how->lpAddress, how->dwAddressSize);
			size += how->dwAddressSize;
		}
		made->size = size;
	}
	for (index = 0; index < 4; ++index)
		give_back(texts[index]);
	return made;
}

static const WCHAR *way_text(const packed_way *way, DWORD at) { return at ? (const WCHAR *)((const BYTE *)way + at) : NULL; }

HRESULT show_way(const packed_way *way, BOOL narrow, void *out, DWORD *size)
{
	sheet made = {out, *size};
	DPLCONNECTION how = {sizeof how, way->flags}, *const place = lay(&made, NULL, sizeof how);
	const DPSESSIONDESC2 about = {sizeof about, way->session_flags, way->instance, way->application, way->most_players, way->players, {NULL}, {NULL},
		way->reserved[0], way->reserved[1], way->user[0], way->user[1], way->user[2], way->user[3]};
	how.lpSessionDesc = lay_session(&made, &about, way_text(way, way->session_name), way_text(way, way->password), narrow);
	if (way->has_player) {
		DPNAME name = {sizeof name}, *const names = lay(&made, NULL, sizeof name);
		name.lpszShortName = lay_text(&made, way_text(way, way->brief), narrow);
		name.lpszLongName = lay_text(&made, way_text(way, way->formal), narrow);
		if (names)
			*names = name;
		how.lpPlayerName = names;
	}
	how.guidSP = way->provider;
	how.lpAddress = lay(&made, way->address ? (const BYTE *)way + way->address : NULL, way->address_size);
	how.dwAddressSize = way->address_size;
	if (place)
		*place = how;
	return finish_sheet(&made, size);
}

/* ---- the shared memory ---- */

enum { WAY_ROOM = 0x4000, BOX_ROOM = 0x10000 };

/* Messages lie one behind the other, each after its size and its flags. */
typedef struct {
	DWORD used;
	BYTE bytes[BOX_ROOM];
} box;

typedef struct {
	DWORD way_size;
	BYTE way[WAY_ROOM];
	box boxes[2];
} shared;

struct link {
	HANDLE memory, guard, rings[2], ready;
	shared *view;
};

static void name_of(WCHAR out[64], const WCHAR *what, DWORD process) { wsprintfW(out, L"Raven DirectPlay lobby %s %08x", what, process); }

static link *bind_link(DWORD process, BOOL make)
{
	static const WCHAR *const names[5] = {L"memory", L"guard", L"up", L"down", L"ready"};
	link *const made = make_room(sizeof *made);
	WCHAR text[64];
	if (!made)
		return NULL;
	name_of(text, names[0], process);
	made->memory = make ? CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, sizeof(shared), text) :
		OpenFileMappingW(FILE_MAP_WRITE | FILE_MAP_READ, FALSE, text);
	if (!made->memory || !(made->view = MapViewOfFile(made->memory, FILE_MAP_WRITE | FILE_MAP_READ, 0, 0, sizeof(shared)))) {
		close_link(made);
		return NULL;
	}
	name_of(text, names[1], process);
	made->guard = CreateMutexW(NULL, FALSE, text);
	name_of(text, names[2], process);
	made->rings[TRUE] = CreateEventW(NULL, FALSE, FALSE, text);
	name_of(text, names[3], process);
	made->rings[FALSE] = CreateEventW(NULL, FALSE, FALSE, text);
	name_of(text, names[4], process);
	made->ready = CreateEventW(NULL, TRUE, FALSE, text);
	return made;
}

link *make_link(DWORD process) { return bind_link(process, TRUE); }
link *open_link(DWORD process) { return bind_link(process, FALSE); }

void close_link(link *self)
{
	const HANDLE handles[5] = {self->memory, self->guard, self->rings[0], self->rings[1], self->ready};
	int index;
	if (self->view)
		UnmapViewOfFile(self->view);
	for (index = 0; index < 5; ++index)
		if (handles[index])
			CloseHandle(handles[index]);
	give_back(self);
}

HANDLE link_rings(link *self, BOOL up) { return self->rings[!!up]; }
HANDLE link_ready(link *self) { return self->ready; }

HRESULT put_way(link *self, const packed_way *way)
{
	if (way->size > WAY_ROOM)
		return DPERR_BUFFERTOOLARGE;
	WaitForSingleObject(self->guard, INFINITE);
	memcpy(self->view->way, way, way->size);
	self->view->way_size = way->size;
	ReleaseMutex(self->guard);
	SetEvent(self->ready);
	return DP_OK;
}

/* Whether a text of the block ends inside of it. */
static BOOL ends_inside(const packed_way *way, DWORD at)
{
	if (!at)
		return TRUE;
	for (; at + sizeof(WCHAR) <= way->size; at += sizeof(WCHAR))
		if (!*(const WCHAR *)((const BYTE *)way + at))
			return TRUE;
	return FALSE;
}

packed_way *get_way(link *self)
{
	packed_way *made = NULL;
	WaitForSingleObject(self->guard, INFINITE);
	if (self->view->way_size >= sizeof *made && self->view->way_size <= WAY_ROOM)
		made = copy_bytes(self->view->way, self->view->way_size);
	if (made)
		made->size = self->view->way_size;
	ReleaseMutex(self->guard);
	if (made && (!ends_inside(made, made->session_name) || !ends_inside(made, made->password) || !ends_inside(made, made->brief) ||
		!ends_inside(made, made->formal) || made->address_size > made->size || made->address > made->size - made->address_size)) {
		give_back(made);
		made = NULL;
	}
	return made;
}

void drop_way(link *self)
{
	WaitForSingleObject(self->guard, INFINITE);
	self->view->way_size = 0;
	ReleaseMutex(self->guard);
	ResetEvent(self->ready);
}

HRESULT send_up(link *self, BOOL up, DWORD flags, const void *bytes, DWORD size)
{
	box *const into = &self->view->boxes[!!up];
	const DWORD head[2] = {size, flags}, whole = sizeof head + ((size + 3) & ~3u);
	HRESULT status = DP_OK;
	if (size > BOX_ROOM - sizeof head)
		return DPERR_BUFFERTOOLARGE;
	WaitForSingleObject(self->guard, INFINITE);
	if (into->used > BOX_ROOM || whole > BOX_ROOM - into->used)
		status = DPERR_BUSY;
	else {
		memcpy(into->bytes + into->used, head, sizeof head);
		memcpy(into->bytes + into->used + sizeof head, bytes, size);
		into->used += whole;
	}
	ReleaseMutex(self->guard);
	if (SUCCEEDED(status))
		SetEvent(self->rings[!!up]);
	return status;
}

HRESULT take_down(link *self, BOOL up, DWORD *flags, void *bytes, DWORD *size)
{
	box *const from = &self->view->boxes[!!up];
	const DWORD room = *size;
	HRESULT status = DP_OK;
	DWORD head[2], whole;
	WaitForSingleObject(self->guard, INFINITE);
	memcpy(head, from->bytes, sizeof head);
	whole = sizeof head + ((head[0] + 3) & ~3u);
	if (from->used < sizeof head || from->used > BOX_ROOM || head[0] > BOX_ROOM || whole > from->used)
		status = DPERR_NOMESSAGES;
	else {
		*size = head[0];
		*flags = head[1];
		if (!bytes || room < head[0])
			status = DPERR_BUFFERTOOSMALL;
		else {
			memcpy(bytes, from->bytes + sizeof head, head[0]);
			from->used -= whole;
			memmove(from->bytes, from->bytes + whole, from->used);
		}
	}
	ReleaseMutex(self->guard);
	return status;
}
