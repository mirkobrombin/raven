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
