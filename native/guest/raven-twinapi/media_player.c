/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Windows.Media.Playback.MediaPlayer with its session, over the media engine of mfmediaengine.dll. Without a surface of the compositor the
 * pictures go to the program through the frame server: VideoFrameAvailable says that there is a new one, and CopyFrameToVideoSurface
 * copies it. Events come on the engine's thread or on that of the frames, never on the program's. */
#include "media.h"
#include <initguid.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfmediaengine.h>
#include <oleauto.h>
#undef GetCurrentTime

#ifndef RO_E_CLOSED
#define RO_E_CLOSED ((HRESULT)0x80000013)
#endif

static const IID iid_player = {0x381a83cb, 0x6fff, 0x499b, {0x8d, 0x64, 0x28, 0x85, 0xdf, 0xc1, 0x24, 0x9e}};
static const IID iid_player2 = {0x3c841218, 0x2123, 0x4fc5, {0x90, 0x82, 0x2f, 0x88, 0x3f, 0x77, 0xbd, 0xf5}};
static const IID iid_player3 = {0xee0660da, 0x031b, 0x4feb, {0xbd, 0x9b, 0x92, 0xe0, 0xa0, 0xa8, 0xd2, 0x99}};
static const IID iid_player4 = {0x80035db0, 0x7448, 0x4770, {0xaf, 0xcf, 0x2a, 0x57, 0x45, 0x09, 0x14, 0xc5}};
static const IID iid_player5 = {0xcfe537fd, 0xf86a, 0x4446, {0xbf, 0x4d, 0xc8, 0xe7, 0x92, 0xb7, 0xb4, 0xb3}};
static const IID iid_player_source = {0xbd4f8897, 0x1423, 0x4c3e, {0x82, 0xc5, 0x0f, 0xb1, 0xaf, 0x94, 0xf7, 0x15}};
static const IID iid_player_source2 = {0x82449b9f, 0x7322, 0x4c0b, {0xb0, 0x3b, 0x3e, 0x69, 0xa4, 0x82, 0x60, 0xc5}};
static const IID iid_session = {0xc32b683d, 0x0407, 0x41ba, {0x89, 0x46, 0x8b, 0x34, 0x5a, 0x5a, 0x54, 0x35}};
static const IID iid_commands = {0x5acee5a6, 0x5cb6, 0x4a5a, {0x85, 0x21, 0xcc, 0x86, 0xb1, 0xc1, 0xed, 0x37}};
static const IID iid_failed_args = {0x2744e9b9, 0xa7e3, 0x4f16, {0xba, 0xc4, 0x79, 0x14, 0xeb, 0xc0, 0x83, 0x01}};
static const IID iid_surface_access = {0xa9b3d012, 0x3df2, 0x4ee3, {0xb8, 0xd1, 0x86, 0x95, 0xf4, 0x57, 0xd3, 0xc1}};
static const IID iid_closable = {0x30d5a829, 0x7fa4, 0x4026, {0x83, 0xbb, 0xd7, 0x5b, 0xae, 0x4e, 0xa9, 0x9e}};

/* MediaPlayerState and MediaPlaybackState share these numbers. */
enum { NOTHING, OPENING, BUFFERING, PLAYING, PAUSED };

/* Four events are the player's and the session's alike. */
enum {
	MEDIA_OPENED, MEDIA_ENDED, MEDIA_FAILED, STATE_CHANGED, RATE_CHANGED, VOLUME_CHANGED, SEEK_COMPLETED, BUFFERING_STARTED, BUFFERING_ENDED,
	MUTED_CHANGED, SOURCE_CHANGED, FRAME_AVAILABLE,
	SESSION_STATE, SESSION_RATE, SESSION_SEEK, SESSION_BUFFERING_STARTED, SESSION_BUFFERING_ENDED, SESSION_BUFFERING, SESSION_DOWNLOAD,
	SESSION_LENGTH, SESSION_POSITION, SESSION_SIZE, EVENTS
};

struct player;

/* What the player, its session and the thread of the frames hold together. It outlives the player, which it only knows. */
struct core {
	LONG refs;
	SRWLOCK lock;
	struct player *player;
	IMFMediaEngineEx *engine;
	struct ear *ear;
	BOOL closed, plays_itself, frames, pumping;
	INT32 state, category, device;
	double volume;
	BOOL muted;
	/* What is played: the item or the source the program gave, and the source behind it. */
	IUnknown *given;
	struct media_item *item;
	struct media_source *source;
	struct listeners events[EVENTS];
};

struct player {
	struct object base;
	struct core *core;
	struct object *session, *commands;
};

struct session {
	struct object base;
	struct core *core;
	boolean enabled;
};

static struct core *core_at(void *iface) { return ((struct player *)owner(iface))->core; }
static struct core *session_core(void *iface) { return ((struct session *)owner(iface))->core; }

static LONGLONG units(double seconds) { return seconds > 0 && seconds < 9e11 ? (LONGLONG)(seconds * 10000000.0 + 0.5) : 0; }

/* ---- The core ---- */

/* What the engine calls. The engine holds it and it only knows the core, so that the core can let the engine go. */
struct ear {
	IMFMediaEngineNotify face;
	LONG refs;
	SRWLOCK lock;
	struct core *core;
};

static ULONG WINAPI ear_reference(IMFMediaEngineNotify *face) { return InterlockedIncrement(&((struct ear *)face)->refs); }

static ULONG WINAPI ear_release(IMFMediaEngineNotify *face)
{
	const LONG left = InterlockedDecrement(&((struct ear *)face)->refs);
	if (!left)
		FREE(face);
	return left;
}

static HRESULT WINAPI ear_query(IMFMediaEngineNotify *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = same(iid, &iid_unknown) || same(iid, &iid_agile) || same(iid, &IID_IMFMediaEngineNotify) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	ear_reference(face);
	return S_OK;
}

/* Another reference to something that is only known, unless its last one is gone. */
static BOOL hold_known(LONG *count)
{
	LONG refs = *(volatile LONG *)count;
	while (refs) {
		const LONG seen = InterlockedCompareExchange(count, refs + 1, refs);
		if (seen == refs)
			return TRUE;
		refs = seen;
	}
	return FALSE;
}

static void core_release(struct core *self)
{
	if (InterlockedDecrement(&self->refs))
		return;
	if (self->ear) {
		AcquireSRWLockExclusive(&self->ear->lock);
		self->ear->core = NULL;
		ReleaseSRWLockExclusive(&self->ear->lock);
		ear_release(&self->ear->face);
	}
	if (self->engine)
		IMFMediaEngineEx_Shutdown(self->engine);
	release(self->engine);
	for (unsigned index = 0; index < EVENTS; ++index)
		listeners_free(&self->events[index]);
	release(self->given);
	media_item_drop(self->item);
	media_source_drop(self->source);
	FREE(self);
}

/* What is played now, each with a reference: the program may set another film meanwhile. */
static struct media_source *film_now(struct core *self, struct media_item **item)
{
	AcquireSRWLockShared(&self->lock);
	struct media_source *const source = self->source;
	*item = self->item;
	if (source)
		object_reference(face_of((struct object *)source, 0));
	if (*item)
		object_reference(face_of((struct object *)*item, 0));
	ReleaseSRWLockShared(&self->lock);
	return source;
}

static void film_done(struct media_source *source, struct media_item *item)
{
	media_source_drop(source);
	media_item_drop(item);
}

/* The player with a reference, unless the program let it go. */
static struct player *living(struct core *self)
{
	AcquireSRWLockShared(&self->lock);
	struct player *const player = self->player && hold_known(&self->player->base.refs) ? self->player : NULL;
	ReleaseSRWLockShared(&self->lock);
	return player;
}

/* The sender is the player or its session, by the event. */
static void announce(struct core *self, unsigned event, void *arguments)
{
	struct player *const player = living(self);
	if (!player)
		return;
	listeners_raise(&self->events[event], face_of(event < SESSION_STATE ? &player->base : player->session, 0), arguments);
	release(face_of(&player->base, 0));
}

static void set_state(struct core *self, INT32 state)
{
	const INT32 before = InterlockedExchange((LONG *)&self->state, state);
	if (before == state)
		return;
	if (state == BUFFERING) {
		announce(self, BUFFERING_STARTED, NULL);
		announce(self, SESSION_BUFFERING_STARTED, NULL);
	}
	announce(self, STATE_CHANGED, NULL);
	announce(self, SESSION_STATE, NULL);
	if (before == BUFFERING) {
		announce(self, BUFFERING_ENDED, NULL);
		announce(self, SESSION_BUFFERING_ENDED, NULL);
	}
}

/* ---- What went wrong ---- */

struct failure {
	struct object base;
	INT32 error;
	HRESULT cause;
};

static void free_failure(struct object *base) {}
static HRESULT WINAPI failure_error(void *iface, INT32 *out) { return out ? (*out = ((struct failure *)owner(iface))->error, S_OK) : E_POINTER; }
static HRESULT WINAPI failure_cause(void *iface, HRESULT *out) { return out ? (*out = ((struct failure *)owner(iface))->cause, S_OK) : E_POINTER; }
static HRESULT WINAPI failure_text(void *iface, HSTRING *out) { return out ? (*out = NULL, S_OK) : E_POINTER; }
TABLE(failure_table, 0, INSPECTABLE, (const void *)failure_error, (const void *)failure_cause, (const void *)failure_text);
static const struct face_iid failure_iids[] = {{&iid_failed_args, 0}, {NULL, 0}};
static const struct kind failure_kind = {"MediaPlayerFailedEventArgs", L"Windows.Media.Playback.MediaPlayerFailedEventArgs", failure_iids, free_failure};

static void fail(struct core *self, INT32 error, HRESULT cause)
{
	static const void *const *const tables[] = {failure_table.slots};
	struct failure *arguments = make(sizeof *arguments, &failure_kind, tables, 1);
	struct media_item *item;
	struct media_source *const source = film_now(self, &item);
	if (source)
		media_source_told(source, FAILED(cause) ? cause : E_FAIL, 0);
	film_done(source, item);
	set_state(self, NOTHING);
	if (!arguments)
		return;
	arguments->error = error;
	arguments->cause = cause;
	announce(self, MEDIA_FAILED, face_of(&arguments->base, 0));
	release(face_of(&arguments->base, 0));
}

/* ---- What the engine says ---- */

static void opened(struct core *self)
{
	IMFMediaEngineEx *const engine = self->engine;
	INT64 start = 0, limit = 0;
	struct media_item *item;
	struct media_source *const source = film_now(self, &item);
	if (source)
		media_source_told(source, S_OK, units(IMFMediaEngineEx_GetDuration(engine)));
	if (item) {
		media_item_told(item, IMFMediaEngineEx_HasVideo(engine), IMFMediaEngineEx_HasAudio(engine));
		media_item_part(item, &start, &limit);
	}
	film_done(source, item);
	if (start)
		IMFMediaEngineEx_SetCurrentTime(engine, start / 10000000.0);
	announce(self, SESSION_LENGTH, NULL);
	if (IMFMediaEngineEx_HasVideo(engine))
		announce(self, SESSION_SIZE, NULL);
	if (self->state == OPENING)
		set_state(self, IMFMediaEngineEx_IsPaused(engine) ? PAUSED : BUFFERING);
	announce(self, MEDIA_OPENED, NULL);
}

/* An item may end before its film does. */
static void moved(struct core *self)
{
	INT64 start = 0, limit = 0;
	struct media_item *item;
	struct media_source *const source = film_now(self, &item);
	if (item)
		media_item_part(item, &start, &limit);
	film_done(source, item);
	if (limit && self->state == PLAYING && units(IMFMediaEngineEx_GetCurrentTime(self->engine)) >= start + limit) {
		if (IMFMediaEngineEx_GetLoop(self->engine))
			IMFMediaEngineEx_SetCurrentTime(self->engine, start / 10000000.0);
		else {
			IMFMediaEngineEx_Pause(self->engine);
			announce(self, MEDIA_ENDED, NULL);
		}
	}
	announce(self, SESSION_POSITION, NULL);
}

static void heard(struct core *self)
{
	const double volume = IMFMediaEngineEx_GetVolume(self->engine);
	const BOOL muted = IMFMediaEngineEx_GetMuted(self->engine) != 0;
	const BOOL louder = volume != self->volume, other = muted != self->muted;
	self->volume = volume;
	self->muted = muted;
	if (louder)
		announce(self, VOLUME_CHANGED, NULL);
	if (other)
		announce(self, MUTED_CHANGED, NULL);
}

static void hear(struct core *self, DWORD event, DWORD_PTR first, DWORD second)
{
	if (self->closed || !self->engine || !self->given)
		return;
	switch (event) {
	case MF_MEDIA_ENGINE_EVENT_LOADEDMETADATA:
		opened(self);
		break;
	case MF_MEDIA_ENGINE_EVENT_PLAYING:
		set_state(self, PLAYING);
		break;
	case MF_MEDIA_ENGINE_EVENT_PAUSE:
		set_state(self, PAUSED);
		break;
	case MF_MEDIA_ENGINE_EVENT_WAITING:
		if (self->state == PLAYING)
			set_state(self, BUFFERING);
		break;
	case MF_MEDIA_ENGINE_EVENT_ENDED:
		set_state(self, PAUSED);
		announce(self, MEDIA_ENDED, NULL);
		break;
	case MF_MEDIA_ENGINE_EVENT_SEEKED:
		announce(self, SEEK_COMPLETED, NULL);
		announce(self, SESSION_SEEK, NULL);
		break;
	case MF_MEDIA_ENGINE_EVENT_TIMEUPDATE:
		moved(self);
		break;
	case MF_MEDIA_ENGINE_EVENT_RATECHANGE:
		announce(self, RATE_CHANGED, NULL);
		announce(self, SESSION_RATE, NULL);
		break;
	case MF_MEDIA_ENGINE_EVENT_VOLUMECHANGE:
		heard(self);
		break;
	case MF_MEDIA_ENGINE_EVENT_ERROR:
		fail(self, (INT32)first, (HRESULT)second);
		break;
	}
}

static HRESULT WINAPI ear_event(IMFMediaEngineNotify *face, DWORD event, DWORD_PTR first, DWORD second)
{
	struct ear *const self = (struct ear *)face;
	if (event == MF_MEDIA_ENGINE_EVENT_NOTIFYSTABLESTATE) {
		SetEvent((HANDLE)first);
		return S_OK;
	}
	AcquireSRWLockShared(&self->lock);
	struct core *const core = self->core && hold_known(&self->core->refs) ? self->core : NULL;
	ReleaseSRWLockShared(&self->lock);
	if (core) {
		hear(core, event, first, second);
		core_release(core);
	}
	return S_OK;
}

static IMFMediaEngineNotifyVtbl ear_table = {ear_query, ear_reference, ear_release, ear_event};

/* ---- The frames ---- */

/* Asks the engine for new pictures as long as the program wants to hear of them. */
static DWORD WINAPI pump(void *parameter)
{
	struct core *const self = parameter;
	LONGLONG time;
	for (;;) {
		AcquireSRWLockExclusive(&self->lock);
		const BOOL ends = self->closed || !self->player || !self->frames;
		if (ends)
			self->pumping = FALSE;
		ReleaseSRWLockExclusive(&self->lock);
		if (ends)
			break;
		if (IMFMediaEngineEx_OnVideoStreamTick(self->engine, &time) == S_OK)
			announce(self, FRAME_AVAILABLE, NULL);
		else
			Sleep(4);
	}
	core_release(self);
	return 0;
}

static HRESULT want_frames(struct core *self, BOOL wanted)
{
	HANDLE thread = NULL;
	AcquireSRWLockExclusive(&self->lock);
	const BOOL starts = wanted && !self->pumping && !self->closed;
	self->frames = wanted;
	self->pumping |= starts;
	ReleaseSRWLockExclusive(&self->lock);
	if (!starts)
		return S_OK;
	InterlockedIncrement(&self->refs);
	if ((thread = CreateThread(NULL, 0, pump, self, 0, NULL))) {
		CloseHandle(thread);
		return S_OK;
	}
	self->pumping = FALSE;
	core_release(self);
	return E_OUTOFMEMORY;
}

/* A surface of Windows.Graphics.DirectX.Direct3D11 is one of DXGI. */
static HRESULT copy_frame(struct core *self, IUnknown *surface, const RECT *place)
{
	IUnknown *access = NULL;
	ID3D11Texture2D *texture = NULL;
	D3D11_TEXTURE2D_DESC about;
	RECT all;
	if (!surface)
		return E_INVALIDARG;
	if (self->closed)
		return RO_E_CLOSED;
	HRESULT result = surface->lpVtbl->QueryInterface(surface, &iid_surface_access, (void **)&access);
	/* IDirect3DDxgiInterfaceAccess.GetInterface follows IUnknown. */
	if (SUCCEEDED(result))
		result = ((HRESULT (WINAPI *)(void *, REFIID, void **))method(access, 3))(access, &IID_ID3D11Texture2D, (void **)&texture);
	if (SUCCEEDED(result)) {
		ID3D11Texture2D_GetDesc(texture, &about);
		SetRect(&all, 0, 0, about.Width, about.Height);
		result = IMFMediaEngineEx_TransferVideoFrame(self->engine, (IUnknown *)texture, NULL, place ? place : &all, NULL);
	}
	release(texture);
	release(access);
	return result;
}

/* ---- What is played ---- */

/* The engine starts to open the film at once, as Windows does. */
static HRESULT open_film(struct core *self, struct media_source *source)
{
	IMFMediaEngineEx *const engine = self->engine;
	IMFByteStream *bytes = NULL;
	BSTR address;
	HRESULT result;
	media_source_opening(source);
	if (media_source_address(source)) {
		if (!(address = SysAllocString(media_source_address(source))))
			return E_OUTOFMEMORY;
		result = IMFMediaEngineEx_SetSource(engine, address);
	} else {
		if (FAILED(result = media_source_bytes(source, (void **)&bytes)))
			return result;
		address = SysAllocString(L"");
		result = IMFMediaEngineEx_SetSourceFromByteStream(engine, bytes, address);
	}
	SysFreeString(address);
	release(bytes);
	return result;
}

static HRESULT set_film(struct core *self, IUnknown *given)
{
	struct media_item *item = media_item_of(given);
	struct media_source *source = NULL;
	HRESULT result = S_OK;
	if (self->closed)
		result = RO_E_CLOSED;
	else if (item) {
		source = media_item_source(item);
		object_reference(face_of((struct object *)source, 0));
	} else if (given && !(source = media_source_of(given)))
		result = missing("MediaPlayer.Source of this kind");
	if (FAILED(result)) {
		media_item_drop(item);
		return result;
	}
	reference(given);
	/* Events of the film before this one count for nothing from here on. */
	AcquireSRWLockExclusive(&self->lock);
	IUnknown *const old_given = self->given;
	struct media_item *const old_item = self->item;
	struct media_source *const old_source = self->source;
	self->given = given;
	self->item = item;
	self->source = source;
	ReleaseSRWLockExclusive(&self->lock);
	release(old_given);
	media_item_drop(old_item);
	media_source_drop(old_source);
	announce(self, SOURCE_CHANGED, NULL);
	if (!given) {
		IMFMediaEngineEx_Pause(self->engine);
		set_state(self, NOTHING);
		return S_OK;
	}
	set_state(self, OPENING);
	if (FAILED(result = open_film(self, source)))
		fail(self, MF_MEDIA_ENGINE_ERR_SRC_NOT_SUPPORTED, result);
	return S_OK;
}

/* A source the player makes for itself out of what the older methods take. */
static HRESULT set_made(struct core *self, HRESULT (*make_source)(void *, void **), void *from)
{
	void *source = NULL;
	if (!from)
		return set_film(self, NULL);
	HRESULT result = make_source(from, &source);
	if (SUCCEEDED(result))
		result = set_film(self, source);
	release(source);
	return result;
}

/* ---- The methods the player and its session share ---- */

#define ENGINE_OR_LEAVE(core) \
	IMFMediaEngineEx *const engine = (core)->engine; \
	if ((core)->closed) \
		return RO_E_CLOSED

static HRESULT get_length(struct core *core, INT64 *out)
{
	ENGINE_OR_LEAVE(core);
	return out ? (*out = units(IMFMediaEngineEx_GetDuration(engine)), S_OK) : E_POINTER;
}

static HRESULT get_position(struct core *core, INT64 *out)
{
	ENGINE_OR_LEAVE(core);
	return out ? (*out = units(IMFMediaEngineEx_GetCurrentTime(engine)), S_OK) : E_POINTER;
}

static HRESULT set_position(struct core *core, INT64 position)
{
	ENGINE_OR_LEAVE(core);
	return position < 0 ? E_INVALIDARG : IMFMediaEngineEx_SetCurrentTime(engine, position / 10000000.0);
}

static HRESULT get_rate(struct core *core, double *out)
{
	ENGINE_OR_LEAVE(core);
	return out ? (*out = IMFMediaEngineEx_GetPlaybackRate(engine), S_OK) : E_POINTER;
}

static HRESULT set_rate(struct core *core, double rate)
{
	ENGINE_OR_LEAVE(core);
	/* The rate of the next film too. */
	IMFMediaEngineEx_SetDefaultPlaybackRate(engine, rate);
	return IMFMediaEngineEx_SetPlaybackRate(engine, rate);
}

static HRESULT is_open(struct core *core, boolean *out) { return answer_flag(out, core->state > OPENING); }
static HRESULT get_state(struct core *core, INT32 *out) { return out ? (*out = core->state, S_OK) : E_POINTER; }
static HRESULT get_progress(struct core *core, double *out) { return out ? (*out = core->state > BUFFERING, S_OK) : E_POINTER; }

/* ---- The player ---- */

#define PLAYER_EVENT(name, event) \
	static HRESULT WINAPI add_##name(void *iface, void *handler, INT64 *token) { return listeners_add(&core_at(iface)->events[event], handler, token); } \
	static HRESULT WINAPI remove_##name(void *iface, INT64 token) { return listeners_remove(&core_at(iface)->events[event], token); }
PLAYER_EVENT(opened, MEDIA_OPENED)
PLAYER_EVENT(ended, MEDIA_ENDED)
PLAYER_EVENT(failed, MEDIA_FAILED)
PLAYER_EVENT(state, STATE_CHANGED)
PLAYER_EVENT(rate, RATE_CHANGED)
PLAYER_EVENT(volume, VOLUME_CHANGED)
PLAYER_EVENT(seek, SEEK_COMPLETED)
PLAYER_EVENT(buffering, BUFFERING_STARTED)
PLAYER_EVENT(buffered, BUFFERING_ENDED)
PLAYER_EVENT(muted, MUTED_CHANGED)
PLAYER_EVENT(source, SOURCE_CHANGED)
PLAYER_EVENT(frame, FRAME_AVAILABLE)

static HRESULT WINAPI player_autoplay(void *iface, boolean *out) { return answer_flag(out, core_at(iface)->plays_itself); }

static HRESULT WINAPI player_set_autoplay(void *iface, boolean value)
{
	ENGINE_OR_LEAVE(core_at(iface));
	core_at(iface)->plays_itself = value != 0;
	return IMFMediaEngineEx_SetAutoPlay(engine, value != 0);
}

static HRESULT WINAPI player_length(void *iface, INT64 *out) { return get_length(core_at(iface), out); }
static HRESULT WINAPI player_position(void *iface, INT64 *out) { return get_position(core_at(iface), out); }
static HRESULT WINAPI player_set_position(void *iface, INT64 value) { return set_position(core_at(iface), value); }
static HRESULT WINAPI player_progress(void *iface, double *out) { return get_progress(core_at(iface), out); }
static HRESULT WINAPI player_state(void *iface, INT32 *out) { return get_state(core_at(iface), out); }
static HRESULT WINAPI player_can(void *iface, boolean *out) { return is_open(core_at(iface), out); }
static HRESULT WINAPI player_no(void *iface, boolean *out) { return answer_flag(out, FALSE); }

static HRESULT WINAPI player_loops(void *iface, boolean *out)
{
	ENGINE_OR_LEAVE(core_at(iface));
	return answer_flag(out, IMFMediaEngineEx_GetLoop(engine) != 0);
}

static HRESULT WINAPI player_set_loops(void *iface, boolean value)
{
	ENGINE_OR_LEAVE(core_at(iface));
	return IMFMediaEngineEx_SetLoop(engine, value != 0);
}

static HRESULT WINAPI player_muted(void *iface, boolean *out)
{
	ENGINE_OR_LEAVE(core_at(iface));
	return answer_flag(out, IMFMediaEngineEx_GetMuted(engine) != 0);
}

static HRESULT WINAPI player_set_muted(void *iface, boolean value)
{
	ENGINE_OR_LEAVE(core_at(iface));
	return IMFMediaEngineEx_SetMuted(engine, value != 0);
}

static HRESULT WINAPI player_rate(void *iface, double *out) { return get_rate(core_at(iface), out); }
static HRESULT WINAPI player_set_rate(void *iface, double value) { return set_rate(core_at(iface), value); }

static HRESULT WINAPI player_volume(void *iface, double *out)
{
	ENGINE_OR_LEAVE(core_at(iface));
	return out ? (*out = IMFMediaEngineEx_GetVolume(engine), S_OK) : E_POINTER;
}

static HRESULT WINAPI player_set_volume(void *iface, double value)
{
	ENGINE_OR_LEAVE(core_at(iface));
	return value >= 0 && value <= 1 ? IMFMediaEngineEx_SetVolume(engine, value) : E_INVALIDARG;
}

static HRESULT WINAPI player_markers(void *iface, void **out) { return missing("MediaPlayer.PlaybackMediaMarkers"); }

static HRESULT WINAPI player_play(void *iface)
{
	ENGINE_OR_LEAVE(core_at(iface));
	return IMFMediaEngineEx_Play(engine);
}

static HRESULT WINAPI player_pause(void *iface)
{
	ENGINE_OR_LEAVE(core_at(iface));
	return IMFMediaEngineEx_Pause(engine);
}

static HRESULT WINAPI player_set_uri(void *iface, void *uri) { return set_made(core_at(iface), media_source_from_uri, uri); }

static HRESULT WINAPI player_transport(void *iface, void **out) { return missing("MediaPlayer.SystemMediaTransportControls"); }
static HRESULT WINAPI player_category(void *iface, INT32 *out) { return out ? (*out = core_at(iface)->category, S_OK) : E_POINTER; }
static HRESULT WINAPI player_set_category(void *iface, INT32 value) { return core_at(iface)->category = value, S_OK; }
static HRESULT WINAPI player_device_type(void *iface, INT32 *out) { return out ? (*out = core_at(iface)->device, S_OK) : E_POINTER; }
static HRESULT WINAPI player_set_device_type(void *iface, INT32 value) { return core_at(iface)->device = value, S_OK; }

static HRESULT WINAPI player_balance(void *iface, double *out)
{
	ENGINE_OR_LEAVE(core_at(iface));
	return out ? (*out = IMFMediaEngineEx_GetBalance(engine), S_OK) : E_POINTER;
}

static HRESULT WINAPI player_set_balance(void *iface, double value)
{
	ENGINE_OR_LEAVE(core_at(iface));
	return value >= -1 && value <= 1 ? IMFMediaEngineEx_SetBalance(engine, value) : E_INVALIDARG;
}

static HRESULT WINAPI player_real_time(void *iface, boolean *out)
{
	WINBOOL on = FALSE;
	ENGINE_OR_LEAVE(core_at(iface));
	IMFMediaEngineEx_GetRealTimeMode(engine, &on);
	return answer_flag(out, on != 0);
}

static HRESULT WINAPI player_set_real_time(void *iface, boolean value)
{
	ENGINE_OR_LEAVE(core_at(iface));
	return IMFMediaEngineEx_SetRealTimeMode(engine, value != 0);
}

/* Pictures for one eye. */
static HRESULT WINAPI player_stereo(void *iface, INT32 *out) { return out ? (*out = 0, S_OK) : E_POINTER; }
static HRESULT WINAPI player_set_stereo(void *iface, INT32 value) { return value ? missing("MediaPlayer.StereoscopicVideoRenderMode") : S_OK; }
static HRESULT WINAPI player_breaks(void *iface, void **out) { return missing("MediaPlayer.BreakManager"); }

static HRESULT WINAPI player_commands(void *iface, void **out)
{
	if (!out)
		return E_POINTER;
	reference(*out = face_of(((struct player *)owner(iface))->commands, 0));
	return S_OK;
}

/* The default device, which is what nothing means. */
static HRESULT WINAPI player_device(void *iface, void **out) { return answer_null(out); }
static HRESULT WINAPI player_set_device(void *iface, void *value) { return value ? missing("MediaPlayer.AudioDevice") : S_OK; }
static HRESULT WINAPI player_timeline(void *iface, void **out) { return answer_null(out); }
static HRESULT WINAPI player_set_timeline(void *iface, void *value) { return value ? missing("MediaPlayer.TimelineController") : S_OK; }
static HRESULT WINAPI player_offset(void *iface, INT64 *out) { return out ? (*out = 0, S_OK) : E_POINTER; }
static HRESULT WINAPI player_set_offset(void *iface, INT64 value) { return value ? missing("MediaPlayer.TimelineControllerPositionOffset") : S_OK; }

static HRESULT WINAPI player_session(void *iface, void **out)
{
	if (!out)
		return E_POINTER;
	reference(*out = face_of(((struct player *)owner(iface))->session, 0));
	return S_OK;
}

static HRESULT WINAPI player_forward(void *iface)
{
	ENGINE_OR_LEAVE(core_at(iface));
	return IMFMediaEngineEx_FrameStep(engine, TRUE);
}

static HRESULT WINAPI player_backward(void *iface)
{
	ENGINE_OR_LEAVE(core_at(iface));
	return IMFMediaEngineEx_FrameStep(engine, FALSE);
}

static HRESULT WINAPI player_casting(void *iface, void **out) { return missing("MediaPlayer.GetAsCastingSource"); }

struct extent {
	float width, height;
};
struct part {
	float x, y, width, height;
};

static HRESULT WINAPI player_surface_size(void *iface, struct extent size) { return S_OK; }
static HRESULT WINAPI player_surface(void *iface, void *compositor, void **out) { return missing("MediaPlayer.GetSurface"); }

static HRESULT WINAPI player_frames(void *iface, boolean *out) { return answer_flag(out, core_at(iface)->frames); }
static HRESULT WINAPI player_set_frames(void *iface, boolean value) { return want_frames(core_at(iface), value != 0); }
static HRESULT WINAPI player_copy(void *iface, void *surface) { return copy_frame(core_at(iface), surface, NULL); }

static HRESULT WINAPI player_copy_part(void *iface, void *surface, struct part part)
{
	RECT place;
	SetRect(&place, (int)part.x, (int)part.y, (int)(part.x + part.width), (int)(part.y + part.height));
	return copy_frame(core_at(iface), surface, &place);
}

static HRESULT WINAPI player_copy_stereo(void *iface, void *left, void *right) { return missing("MediaPlayer.CopyFrameToStereoscopicVideoSurfaces"); }

static HRESULT WINAPI player_protection(void *iface, void **out) { return answer_null(out); }
static HRESULT WINAPI player_set_protection(void *iface, void *value) { return value ? missing("MediaPlayer.ProtectionManager") : S_OK; }
static HRESULT WINAPI player_set_file(void *iface, void *file) { return set_made(core_at(iface), media_source_from_file, file); }
static HRESULT WINAPI player_set_stream(void *iface, void *stream) { return set_made(core_at(iface), media_source_from_stream, stream); }
static HRESULT WINAPI player_set_media(void *iface, void *source) { return set_film(core_at(iface), source); }

/* In the interface of what can be played, which is where a program put it. */
static HRESULT WINAPI player_source(void *iface, void **out)
{
	struct core *const core = core_at(iface);
	IUnknown *given;
	if (!out)
		return E_POINTER;
	*out = NULL;
	AcquireSRWLockShared(&core->lock);
	reference(given = core->given);
	ReleaseSRWLockShared(&core->lock);
	const HRESULT result = given ? given->lpVtbl->QueryInterface(given, &iid_playback_source, out) : S_OK;
	release(given);
	return result;
}

static void close_core(struct core *self)
{
	AcquireSRWLockExclusive(&self->lock);
	const BOOL before = self->closed;
	self->closed = TRUE;
	ReleaseSRWLockExclusive(&self->lock);
	if (!before && self->engine)
		IMFMediaEngineEx_Shutdown(self->engine);
}

static HRESULT WINAPI player_close(void *iface)
{
	close_core(core_at(iface));
	return S_OK;
}

#define EVENT(name) (const void *)add_##name, (const void *)remove_##name
#define NEVER (const void *)event_add, (const void *)event_remove

TABLE(player_table, 0, INSPECTABLE, (const void *)player_autoplay, (const void *)player_set_autoplay, (const void *)player_length,
	(const void *)player_position, (const void *)player_set_position, (const void *)player_progress, (const void *)player_state,
	(const void *)player_can, (const void *)player_can, (const void *)player_loops, (const void *)player_set_loops, (const void *)player_no,
	(const void *)player_muted, (const void *)player_set_muted, (const void *)player_rate, (const void *)player_set_rate,
	(const void *)player_volume, (const void *)player_set_volume, (const void *)player_markers, EVENT(opened), EVENT(ended), EVENT(failed),
	EVENT(state), NEVER, EVENT(rate), EVENT(volume), EVENT(seek), EVENT(buffering), EVENT(buffered), (const void *)player_play,
	(const void *)player_pause, (const void *)player_set_uri);
TABLE(player2_table, 1, INSPECTABLE, (const void *)player_transport, (const void *)player_category, (const void *)player_set_category,
	(const void *)player_device_type, (const void *)player_set_device_type);
TABLE(player3_table, 2, INSPECTABLE, EVENT(muted), EVENT(source), (const void *)player_balance, (const void *)player_set_balance,
	(const void *)player_real_time, (const void *)player_set_real_time, (const void *)player_stereo, (const void *)player_set_stereo,
	(const void *)player_breaks, (const void *)player_commands, (const void *)player_device, (const void *)player_set_device,
	(const void *)player_timeline, (const void *)player_set_timeline, (const void *)player_offset, (const void *)player_set_offset,
	(const void *)player_session, (const void *)player_forward, (const void *)player_backward, (const void *)player_casting);
TABLE(player4_table, 3, INSPECTABLE, (const void *)player_surface_size, (const void *)player_surface);
TABLE(player5_table, 4, INSPECTABLE, EVENT(frame), (const void *)player_frames, (const void *)player_set_frames, (const void *)player_copy,
	(const void *)player_copy_part, (const void *)player_copy_stereo);
TABLE(player_source_table, 5, INSPECTABLE, (const void *)player_protection, (const void *)player_set_protection,
	(const void *)player_set_file, (const void *)player_set_stream, (const void *)player_set_media);
TABLE(player_source2_table, 6, INSPECTABLE, (const void *)player_source, (const void *)player_set_media);
TABLE(player_closable_table, 7, INSPECTABLE, (const void *)player_close);
static const struct face_iid player_iids[] = {{&iid_player, 0}, {&iid_player2, 1}, {&iid_player3, 2}, {&iid_player4, 3}, {&iid_player5, 4},
	{&iid_player_source, 5}, {&iid_player_source2, 6}, {&iid_closable, 7}, {NULL, 0}};

static void free_player(struct object *base)
{
	struct player *self = (struct player *)base;
	AcquireSRWLockExclusive(&self->core->lock);
	self->core->player = NULL;
	ReleaseSRWLockExclusive(&self->core->lock);
	close_core(self->core);
	if (self->session)
		release(face_of(self->session, 0));
	if (self->commands)
		release(face_of(self->commands, 0));
	core_release(self->core);
}

static const struct kind player_kind = {"MediaPlayer", L"Windows.Media.Playback.MediaPlayer", player_iids, free_player};

/* ---- Its session ---- */

#define SESSION_EVENT(name, event) \
	static HRESULT WINAPI add_##name(void *iface, void *handler, INT64 *token) { return listeners_add(&session_core(iface)->events[event], handler, token); } \
	static HRESULT WINAPI remove_##name(void *iface, INT64 token) { return listeners_remove(&session_core(iface)->events[event], token); }
SESSION_EVENT(session_state, SESSION_STATE)
SESSION_EVENT(session_rate, SESSION_RATE)
SESSION_EVENT(session_seek, SESSION_SEEK)
SESSION_EVENT(session_buffering, SESSION_BUFFERING_STARTED)
SESSION_EVENT(session_buffered, SESSION_BUFFERING_ENDED)
SESSION_EVENT(session_progress, SESSION_BUFFERING)
SESSION_EVENT(session_download, SESSION_DOWNLOAD)
SESSION_EVENT(session_length, SESSION_LENGTH)
SESSION_EVENT(session_position, SESSION_POSITION)
SESSION_EVENT(session_size, SESSION_SIZE)

static HRESULT WINAPI session_player(void *iface, void **out)
{
	if (!out)
		return E_POINTER;
	struct player *const player = living(session_core(iface));
	*out = player ? face_of(&player->base, 0) : NULL;
	return S_OK;
}

static HRESULT WINAPI session_length(void *iface, INT64 *out) { return get_length(session_core(iface), out); }
static HRESULT WINAPI session_position(void *iface, INT64 *out) { return get_position(session_core(iface), out); }
static HRESULT WINAPI session_set_position(void *iface, INT64 value) { return set_position(session_core(iface), value); }
static HRESULT WINAPI session_state(void *iface, INT32 *out) { return get_state(session_core(iface), out); }
static HRESULT WINAPI session_can(void *iface, boolean *out) { return is_open(session_core(iface), out); }
static HRESULT WINAPI session_rate(void *iface, double *out) { return get_rate(session_core(iface), out); }
static HRESULT WINAPI session_set_rate(void *iface, double value) { return set_rate(session_core(iface), value); }
static HRESULT WINAPI session_progress(void *iface, double *out) { return get_progress(session_core(iface), out); }

static HRESULT natural_size(struct core *core, UINT32 *width, UINT32 *height)
{
	DWORD wide = 0, high = 0;
	ENGINE_OR_LEAVE(core);
	/* Zero until the film is open, and for sound alone. */
	IMFMediaEngineEx_GetNativeVideoSize(engine, &wide, &high);
	*width = wide;
	*height = high;
	return S_OK;
}

static HRESULT WINAPI session_height(void *iface, UINT32 *out)
{
	UINT32 other;
	return out ? natural_size(session_core(iface), &other, out) : E_POINTER;
}

static HRESULT WINAPI session_width(void *iface, UINT32 *out)
{
	UINT32 other;
	return out ? natural_size(session_core(iface), out, &other) : E_POINTER;
}

static HRESULT WINAPI session_part(void *iface, struct part *out) { return out ? (*out = (struct part){0, 0, 1, 1}, S_OK) : E_POINTER; }

static HRESULT WINAPI session_set_part(void *iface, struct part part)
{
	return part.x || part.y || part.width != 1 || part.height != 1 ? missing("MediaPlaybackSession.NormalizedSourceRect") : S_OK;
}

static HRESULT WINAPI session_packing(void *iface, INT32 *out) { return out ? (*out = 0, S_OK) : E_POINTER; }
static HRESULT WINAPI session_set_packing(void *iface, INT32 value) { return value ? missing("MediaPlaybackSession.StereoscopicVideoPackingMode") : S_OK; }

TABLE(session_table, 0, INSPECTABLE, EVENT(session_state), EVENT(session_rate), EVENT(session_seek), EVENT(session_buffering),
	EVENT(session_buffered), EVENT(session_progress), EVENT(session_download), EVENT(session_length), EVENT(session_position),
	EVENT(session_size), (const void *)session_player, (const void *)session_length, (const void *)session_position,
	(const void *)session_set_position, (const void *)session_state, (const void *)session_can, (const void *)session_can,
	(const void *)player_no, (const void *)session_rate, (const void *)session_set_rate, (const void *)session_progress,
	(const void *)session_progress, (const void *)session_height, (const void *)session_width, (const void *)session_part,
	(const void *)session_set_part, (const void *)session_packing, (const void *)session_set_packing);
static const struct face_iid session_iids[] = {{&iid_session, 0}, {NULL, 0}};
static void free_session(struct object *base) { core_release(((struct session *)base)->core); }
static const struct kind session_kind = {"MediaPlaybackSession", L"Windows.Media.Playback.MediaPlaybackSession", session_iids, free_session};

/* ---- Its commands: the keys of a keyboard and of the desktop, which do not reach a player here ---- */

static HRESULT WINAPI commands_enabled(void *iface, boolean *out) { return answer_flag(out, ((struct session *)owner(iface))->enabled); }

static HRESULT WINAPI commands_set_enabled(void *iface, boolean value)
{
	((struct session *)owner(iface))->enabled = value != 0;
	return S_OK;
}

static HRESULT WINAPI commands_behavior(void *iface, void **out) { return missing("MediaPlaybackCommandManager's behaviors"); }

TABLE(commands_table, 0, INSPECTABLE, (const void *)commands_enabled, (const void *)commands_set_enabled, (const void *)session_player,
	(const void *)commands_behavior, (const void *)commands_behavior, (const void *)commands_behavior, (const void *)commands_behavior,
	(const void *)commands_behavior, (const void *)commands_behavior, (const void *)commands_behavior, (const void *)commands_behavior,
	(const void *)commands_behavior, (const void *)commands_behavior, NEVER, NEVER, NEVER, NEVER, NEVER, NEVER, NEVER, NEVER, NEVER, NEVER);
static const struct face_iid commands_iids[] = {{&iid_commands, 0}, {NULL, 0}};
static const struct kind commands_kind = {"MediaPlaybackCommandManager", L"Windows.Media.Playback.MediaPlaybackCommandManager", commands_iids,
	free_session};

static struct object *new_session(struct core *core, const struct kind *kind, const void *const *table)
{
	const void *const *const tables[] = {table};
	struct session *self = make(sizeof *self, kind, tables, 1);
	if (!self)
		return NULL;
	InterlockedIncrement(&core->refs);
	self->core = core;
	self->enabled = TRUE;
	return &self->base;
}

/* ---- The class ---- */

static HRESULT start_engine(struct core *core)
{
	static const CLSID engines = {0xb44392da, 0x499b, 0x446b, {0xa4, 0xcb, 0x00, 0x5f, 0xea, 0xd0, 0xe6, 0xd5}};
	const struct media_foundation *foundation = media_foundation();
	IMFMediaEngineClassFactory *factory = NULL;
	IMFAttributes *attributes = NULL;
	IMFMediaEngine *engine = NULL;
	if (!foundation)
		return E_FAIL;
	if (!(core->ear = ALLOC(sizeof *core->ear)))
		return E_OUTOFMEMORY;
	core->ear->face.lpVtbl = &ear_table;
	core->ear->refs = 1;
	core->ear->core = core;
	HRESULT result = CoCreateInstance(&engines, NULL, CLSCTX_INPROC_SERVER, &IID_IMFMediaEngineClassFactory, (void **)&factory);
	if (SUCCEEDED(result))
		result = foundation->create_attributes((void **)&attributes, 2);
	if (SUCCEEDED(result))
		result = IMFAttributes_SetUnknown(attributes, &MF_MEDIA_ENGINE_CALLBACK, (IUnknown *)&core->ear->face);
	if (SUCCEEDED(result))
		result = IMFAttributes_SetUINT32(attributes, &MF_MEDIA_ENGINE_VIDEO_OUTPUT_FORMAT, DXGI_FORMAT_B8G8R8A8_UNORM);
	if (SUCCEEDED(result))
		result = IMFMediaEngineClassFactory_CreateInstance(factory, 0, attributes, &engine);
	if (SUCCEEDED(result))
		result = IMFMediaEngine_QueryInterface(engine, &IID_IMFMediaEngineEx, (void **)&core->engine);
	release(engine);
	release(attributes);
	release(factory);
	return result;
}

static HRESULT WINAPI make_player(void *iface, IInspectable **out)
{
	static const void *const *const tables[] = {player_table.slots, player2_table.slots, player3_table.slots, player4_table.slots,
		player5_table.slots, player_source_table.slots, player_source2_table.slots, player_closable_table.slots};
	struct player *self;
	struct core *core;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!(core = ALLOC(sizeof *core)))
		return E_OUTOFMEMORY;
	core->refs = 1;
	core->volume = 1;
	if (!(self = make(sizeof *self, &player_kind, tables, ARRAYSIZE(tables)))) {
		core_release(core);
		return E_OUTOFMEMORY;
	}
	self->core = core;
	self->session = new_session(core, &session_kind, session_table.slots);
	self->commands = new_session(core, &commands_kind, commands_table.slots);
	core->player = self;
	const HRESULT result = self->session && self->commands ? start_engine(core) : E_OUTOFMEMORY;
	if (SUCCEEDED(result))
		*out = face_of(&self->base, 0);
	else
		release(face_of(&self->base, 0));
	return result;
}

TABLE(player_factory_table, 0, INSPECTABLE, (const void *)make_player);
static const struct face_iid player_class_iids[] = {{&iid_factory, 0}, {NULL, 0}};
static const struct kind player_class_kind = {"MediaPlayer", L"Windows.Media.Playback.MediaPlayer", player_class_iids, NULL};
struct object media_player_class = {{player_factory_table.slots}, &player_class_kind, 1};
