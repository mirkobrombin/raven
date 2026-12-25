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

static void give(player *self, news *said)
{
	IMFPMediaPlayerCallback *callback;
	EnterCriticalSection(&self->guard);
	if ((callback = self->callback))
		IMFPMediaPlayerCallback_AddRef(callback);
	LeaveCriticalSection(&self->guard);
	if (callback) {
		IMFPMediaPlayerCallback_OnMediaPlayerEvent(callback, &said->header);
		IMFPMediaPlayerCallback_Release(callback);
	}
	if (said->header.eEventType == MFP_EVENT_TYPE_MF) {
		if (said->session.pMediaItem)
			IMFPMediaItem_Release(said->session.pMediaItem);
		IMFMediaEvent_Release(said->session.pMFMediaEvent);
	} else if (said->header.eEventType != MFP_EVENT_TYPE_ERROR && said->plain.pMediaItem)
		IMFPMediaItem_Release(said->plain.pMediaItem);
	drop(said);
	leave_player(self);
}

static void send_news(player *self, news *said)
{
	said->header.pMediaPlayer = &self->face;
	hold_player(self);
	if (self->free_threaded || !PostMessageW(self->messages, TELL, 0, (LPARAM)said))
		give(self, said);
}

static news *make_news(player *self, MFP_EVENT_TYPE type, HRESULT status, item *about)
{
	news *const said = self->callback ? grab(sizeof *said) : NULL;
	if (!said)
		return NULL;
	said->header.eEventType = type;
	said->header.hrEvent = status;
	said->header.eState = self->state;
	if (type != MFP_EVENT_TYPE_ERROR && type != MFP_EVENT_TYPE_MF && about) {
		said->plain.pMediaItem = &about->face;
		IMFPMediaItem_AddRef(&about->face);
	}
	return said;
}

static void tell(player *self, MFP_EVENT_TYPE type, HRESULT status, item *about)
{
	news *const said = make_news(self, type, status, about);
	if (said)
		send_news(self, said);
}

static LRESULT CALLBACK window_message(HWND window, UINT message, WPARAM wide, LPARAM number)
{
	if (message != TELL)
		return DefWindowProcW(window, message, wide, number);
	give(PLAYER(((news *)number)->header.pMediaPlayer), (news *)number);
	return 0;
}

/* ---- What the renderers offer ---- */

static void *service(player *self, const GUID *name, const IID *iid)
{
	void *found = NULL;
	return self->session && SUCCEEDED(MFGetService((IUnknown *)self->session, name, iid, &found)) ? found : NULL;
}

static IMFVideoDisplayControl *display(player *self) { return service(self, &MR_VIDEO_RENDER_SERVICE, &IID_IMFVideoDisplayControl); }

static void apply_sound(player *self)
{
	IMFSimpleAudioVolume *const volume = service(self, &MR_POLICY_VOLUME_SERVICE, &IID_IMFSimpleAudioVolume);
	IMFAudioStreamVolume *const levels = service(self, &MR_STREAM_VOLUME_SERVICE, &IID_IMFAudioStreamVolume);
	UINT32 channels = 0;
	if (volume) {
		IMFSimpleAudioVolume_SetMasterVolume(volume, self->volume);
		IMFSimpleAudioVolume_SetMute(volume, self->mute);
		IMFSimpleAudioVolume_Release(volume);
	}
	if (!levels)
		return;
	if (SUCCEEDED(IMFAudioStreamVolume_GetChannelCount(levels, &channels)) && channels >= 2) {
		IMFAudioStreamVolume_SetChannelVolume(levels, 0, self->balance > 0 ? 1 - self->balance : 1);
		IMFAudioStreamVolume_SetChannelVolume(levels, 1, self->balance < 0 ? 1 + self->balance : 1);
	}
	IMFAudioStreamVolume_Release(levels);
}
