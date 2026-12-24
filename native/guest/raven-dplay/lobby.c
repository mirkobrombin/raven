/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dplayx component: IDirectPlayLobby to IDirectPlayLobby3, which start games and tell them which session to join. */
#include "lobby.h"

static const WCHAR applications[] = L"Software\\Microsoft\\DirectPlay\\Applications";

typedef struct lobby lobby;
typedef struct {
	IDirectPlayLobby3 face;
	lobby *owner;
	BOOL narrow;
} lobby_door;

typedef struct game {
	struct game *next;
	DWORD id;
	link *shares;
	/* `waits` for its end, and `passes` the event of its messages on. */
	HANDLE process, waits, passes;
} game;

struct lobby {
	lobby_door doors[2];
	LONG references;
	CRITICAL_SECTION lock;
	game *games;
};

static lobby_door *of_door(IDirectPlayLobby3 *self) { return CONTAINING_RECORD(self, lobby_door, face); }
static lobby *owner_of(IDirectPlayLobby3 *self) { return of_door(self)->owner; }

/* What this process shares with the lobby that started it, or that will find it. */
static link *own_link;
static HANDLE own_event;

static link *link_of_process(BOOL make)
{
	link *found = own_link, *made;
	if (found)
		return found;
	made = make ? make_link(GetCurrentProcessId()) : open_link(GetCurrentProcessId());
	if (!made)
		return NULL;
	if ((found = InterlockedCompareExchangePointer((void **)&own_link, made, NULL))) {
		close_link(made);
		return found;
	}
	return made;
}

/* ---- identity ---- */

static ULONG reference_lobby(lobby *self) { return InterlockedIncrement(&self->references); }

static void end_game(game *self)
{
	if (self->waits)
		UnregisterWaitEx(self->waits, INVALID_HANDLE_VALUE);
	if (self->passes)
		UnregisterWaitEx(self->passes, INVALID_HANDLE_VALUE);
	CloseHandle(self->process);
	close_link(self->shares);
	give_back(self);
}

static ULONG release_lobby(lobby *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (left)
		return left;
	while (self->games) {
		game *const one = self->games;
		self->games = one->next;
		end_game(one);
	}
	DeleteCriticalSection(&self->lock);
	give_back(self);
	return 0;
}

static HRESULT query_lobby(lobby *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (same(iid, &IID_IUnknown) || same(iid, &IID_IDirectPlayLobby) || same(iid, &IID_IDirectPlayLobby2) || same(iid, &IID_IDirectPlayLobby3))
		*out = &self->doors[FALSE].face;
	else if (same(iid, &IID_IDirectPlayLobbyA) || same(iid, &IID_IDirectPlayLobby2A) || same(iid, &IID_IDirectPlayLobby3A))
		*out = &self->doors[TRUE].face;
	else {
		*out = NULL;
		return E_NOINTERFACE;
	}
	reference_lobby(self);
	return S_OK;
}
