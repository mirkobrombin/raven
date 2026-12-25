/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The player: a media session behind a few plain methods. What the session says comes on its own threads; the program hears of it through a
   window of the thread that made the player, unless it asked for the other threads. */
#include "mfplay.h"

#define TELL WM_USER
#define EFFECTS 8

typedef enum { DO_NOTHING, DO_PLAY, DO_PAUSE, DO_STOP, DO_SEEK, DO_STEP } deed;

/* An event as the program gets it, with room for the largest one. */
typedef struct {
	union {
		MFP_EVENT_HEADER header;
		MFP_PLAY_EVENT plain;
		MFP_RATE_SET_EVENT rate;
		MFP_MEDIAITEM_CREATED_EVENT created;
		MFP_MF_EVENT session;
	};
} news;

typedef struct {
	IUnknown *object;
	BOOL optional;
} effect;

struct player {
	IMFPMediaPlayer face;
	IMFAsyncCallback listener;
	/* Those of the program, and those of everything else. */
	LONG references, uses;
	CRITICAL_SECTION guard;
	IMFPMediaPlayerCallback *callback;
	IMFMediaSession *session;
	HWND messages, video;
	BOOL free_threaded, started;
	MFP_MEDIAPLAYER_STATE state;
	item *current, *coming;
	/* What the session was asked for and has not answered yet. */
	deed asked[16];
	UINT waiting;
	/* Where the next start begins; below zero to go on. */
	LONGLONG place;
	float volume, balance, rate;
	WINBOOL mute;
	MFVideoNormalizedRect part;
	DWORD aspect;
	COLORREF border;
	effect effects[EFFECTS];
};

#define PLAYER(face) ((player *)(face))
#define FROM_LISTENER(face) CONTAINING_RECORD(face, player, listener)

static const WCHAR window_class[] = L"RavenMediaPlayer";
static HINSTANCE module;

/* ---- Its life ---- */

void hold_player(player *self) { InterlockedIncrement(&self->uses); }

void leave_player(player *self)
{
	if (InterlockedDecrement(&self->uses))
		return;
	DeleteCriticalSection(&self->guard);
	drop(self);
}

HRESULT program_player(player *self, IMFPMediaPlayer **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (self->references <= 0)
		return MF_E_SHUTDOWN;
	*out = &self->face;
	IMFPMediaPlayer_AddRef(*out);
	return S_OK;
}

/* ---- Telling the program ---- */
