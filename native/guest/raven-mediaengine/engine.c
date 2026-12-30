/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The engine as a program holds it: every method answers at once, and what takes time is left to the engine's thread. */
#define INITGUID
#include "engine.h"

#define ENGINE(face) ((engine *)(face))

void *grab(SIZE_T size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }
void drop(void *memory)
{
	if (memory)
		HeapFree(GetProcessHeap(), 0, memory);
}

/* ---- Its life ---- */

void hold_engine(engine *self) { InterlockedIncrement(&self->uses); }

void leave_engine(engine *self)
{
	if (InterlockedDecrement(&self->uses))
		return;
	if (self->player)
		IMFPMediaPlayer_Release(self->player);
	if (self->choices)
		IMFMediaEngineSrcElements_Release(self->choices);
	if (self->stream)
		IMFByteStream_Release(self->stream);
	if (self->extension)
		IMFMediaEngineExtension_Release(self->extension);
	if (self->callback)
		IMFMediaEngineNotify_Release(self->callback);
	SysFreeString(self->url);
	CloseHandle(self->bell);
	CloseHandle(self->closing);
	free_canvas(&self->picture);
	DeleteCriticalSection(&self->guard);
	drop(self);
}

static HRESULT WINAPI engine_query(IMFMediaEngineEx *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IMFMediaEngine) || IsEqualIID(iid, &IID_IMFMediaEngineEx) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMFMediaEngineEx_AddRef(face);
	return S_OK;
}

static ULONG WINAPI engine_reference(IMFMediaEngineEx *face) { return InterlockedIncrement(&ENGINE(face)->references); }

static HRESULT WINAPI engine_shutdown(IMFMediaEngineEx *face)
{
	engine *const self = ENGINE(face);
	EnterCriticalSection(&self->guard);
	const BOOL before = self->shut;
	self->shut = TRUE;
	LeaveCriticalSection(&self->guard);
	SetEvent(self->closing);
	return before ? MF_E_SHUTDOWN : S_OK;
}

static ULONG WINAPI engine_release(IMFMediaEngineEx *face)
{
	const LONG left = InterlockedDecrement(&ENGINE(face)->references);
	if (!left) {
		engine_shutdown(face);
		leave_engine(ENGINE(face));
	}
	return left;
}

/* ---- What most methods do ---- */

static HRESULT enter(engine *self)
{
	EnterCriticalSection(&self->guard);
	if (!self->shut)
		return S_OK;
	LeaveCriticalSection(&self->guard);
	return MF_E_SHUTDOWN;
}

static HRESULT leave(engine *self, HRESULT status)
{
	LeaveCriticalSection(&self->guard);
	return status;
}

static HRESULT asked(BOOL done) { return done ? S_OK : E_OUTOFMEMORY; }

/* The film with a reference for the caller, or NULL. */
static IMFPMediaItem *film_of(engine *self)
{
	IMFPMediaItem *film;
	EnterCriticalSection(&self->guard);
	if ((film = self->shut ? NULL : self->item))
		IMFPMediaItem_AddRef(film);
	LeaveCriticalSection(&self->guard);
	return film;
}

/* ---- What is played ---- */

/* Takes over the address and holds the others. */
static HRESULT set_film(engine *self, BSTR url, IMFByteStream *stream, IMFMediaEngineSrcElements *choices)
{
	const HRESULT status = enter(self);
	if (FAILED(status)) {
		SysFreeString(url);
		return status;
	}
	SysFreeString(self->url);
	if (stream)
		IMFByteStream_AddRef(stream);
	if (choices)
		IMFMediaEngineSrcElements_AddRef(choices);
	if (self->stream)
		IMFByteStream_Release(self->stream);
	if (self->choices)
		IMFMediaEngineSrcElements_Release(self->choices);
	self->url = url;
	self->stream = stream;
	self->choices = choices;
	leave(self, S_OK);
	return asked(ask(self, DO_LOAD, 0, 0, 0));
}

static BSTR copy_text(BSTR text) { return text && *text ? SysAllocString(text) : NULL; }

static HRESULT WINAPI engine_elements(IMFMediaEngineEx *face, IMFMediaEngineSrcElements *choices) { return set_film(ENGINE(face), NULL, NULL, choices); }
static HRESULT WINAPI engine_set_source(IMFMediaEngineEx *face, BSTR url) { return set_film(ENGINE(face), copy_text(url), NULL, NULL); }

static HRESULT WINAPI engine_set_stream(IMFMediaEngineEx *face, IMFByteStream *stream, BSTR url)
{
	return stream ? set_film(ENGINE(face), copy_text(url), stream, NULL) : E_POINTER;
}

static HRESULT WINAPI engine_source(IMFMediaEngineEx *face, BSTR *out)
{
	engine *const self = ENGINE(face);
	const HRESULT status = !out ? E_POINTER : enter(self);
	if (FAILED(status))
		return status;
	*out = SysAllocString(self->url ? self->url : L"");
	return leave(self, *out ? S_OK : E_OUTOFMEMORY);
}

static HRESULT WINAPI engine_load(IMFMediaEngineEx *face)
{
	return ENGINE(face)->shut ? MF_E_SHUTDOWN : asked(ask(ENGINE(face), DO_LOAD, 0, 0, 0));
}

static BOOL begins(const WCHAR *text, const WCHAR *with)
{
	const int length = lstrlenW(with);
	return CompareStringOrdinal(text, min(lstrlenW(text), length), with, length, TRUE) == CSTR_EQUAL;
}

static HRESULT WINAPI engine_can_play(IMFMediaEngineEx *face, BSTR type, MF_MEDIA_ENGINE_CANPLAY *out)
{
	static const WCHAR *const pictures[] = {L"video/mp4", L"video/x-m4v", L"video/quicktime", L"video/webm", L"video/x-ms-wmv", L"video/x-ms-asf", L"video/mpeg",
		L"video/avi", L"video/x-msvideo", L"video/ogg"};
	static const WCHAR *const sounds[] = {L"audio/mp4", L"audio/x-m4a", L"audio/aac", L"audio/mpeg", L"audio/mp3", L"audio/wav", L"audio/x-wav", L"audio/webm",
		L"audio/x-ms-wma", L"audio/flac", L"audio/ogg"};
	engine *const self = ENGINE(face);
	BOOL known = FALSE, codecs = FALSE;
	if (!type || !out)
		return E_POINTER;
	*out = MF_MEDIA_ENGINE_CANPLAY_NOT_SUPPORTED;
	if (self->shut)
		return MF_E_SHUTDOWN;
	if (self->extension && SUCCEEDED(IMFMediaEngineExtension_CanPlayType(self->extension, (self->flags & MF_MEDIA_ENGINE_AUDIOONLY) != 0, type, out)) &&
		*out != MF_MEDIA_ENGINE_CANPLAY_NOT_SUPPORTED)
		return S_OK;
	for (UINT32 index = 0; index < ARRAYSIZE(sounds); ++index)
		known |= begins(type, sounds[index]);
	for (UINT32 index = 0; !(self->flags & MF_MEDIA_ENGINE_AUDIOONLY) && index < ARRAYSIZE(pictures); ++index)
		known |= begins(type, pictures[index]);
	/* A container alone may hold what cannot be decoded; one that names its codecs is taken at its word. */
	for (const WCHAR *at = type; *at; ++at)
		codecs |= begins(at, L"codecs=");
	if (known)
		*out = codecs ? MF_MEDIA_ENGINE_CANPLAY_PROBABLY : MF_MEDIA_ENGINE_CANPLAY_MAYBE;
	return S_OK;
}

/* ---- Its state ---- */

static HRESULT WINAPI engine_error(IMFMediaEngineEx *face, IMFMediaError **out)
{
	engine *const self = ENGINE(face);
	HRESULT status = !out ? E_POINTER : enter(self);
	if (FAILED(status))
		return status;
	*out = NULL;
	if (self->error && SUCCEEDED(status = make_error(out))) {
		IMFMediaError_SetErrorCode(*out, self->error);
		IMFMediaError_SetExtendedErrorCode(*out, self->cause);
	}
	return leave(self, status);
}

static HRESULT WINAPI engine_set_error(IMFMediaEngineEx *face, MF_MEDIA_ENGINE_ERR error)
{
	engine *const self = ENGINE(face);
	const HRESULT status = (unsigned)error > MF_MEDIA_ENGINE_ERR_ENCRYPTED ? E_INVALIDARG : enter(self);
	if (FAILED(status))
		return status;
	self->error = error;
	return leave(self, S_OK);
}

/* Up to the length of the film, once it is known: all of a file can be reached. */
static HRESULT whole_range(engine *self, double end, IMFMediaTimeRange **out)
{
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (self->shut)
		return MF_E_SHUTDOWN;
	if (SUCCEEDED(status = make_range(out)) && self->ready && end > 0)
		status = IMFMediaTimeRange_AddRange(*out, 0, end);
	return status;
}

static HRESULT WINAPI engine_buffered(IMFMediaEngineEx *face, IMFMediaTimeRange **out) { return whole_range(ENGINE(face), ENGINE(face)->length, out); }
static HRESULT WINAPI engine_seekable(IMFMediaEngineEx *face, IMFMediaTimeRange **out) { return whole_range(ENGINE(face), ENGINE(face)->length, out); }
static HRESULT WINAPI engine_played(IMFMediaEngineEx *face, IMFMediaTimeRange **out) { return whole_range(ENGINE(face), place_now(ENGINE(face)), out); }

static USHORT WINAPI engine_network(IMFMediaEngineEx *face) { return ENGINE(face)->network; }
static USHORT WINAPI engine_ready(IMFMediaEngineEx *face) { return ENGINE(face)->ready; }
static MF_MEDIA_ENGINE_PRELOAD WINAPI engine_preload(IMFMediaEngineEx *face) { return ENGINE(face)->preload; }
static HRESULT WINAPI engine_set_preload(IMFMediaEngineEx *face, MF_MEDIA_ENGINE_PRELOAD preload)
{
	ENGINE(face)->preload = preload;
	return S_OK;
}

static WINBOOL WINAPI engine_seeking(IMFMediaEngineEx *face) { return ENGINE(face)->seeking; }
static double WINAPI engine_time(IMFMediaEngineEx *face) { return place_now(ENGINE(face)); }
static double WINAPI engine_start_time(IMFMediaEngineEx *face) { return 0; }
/* Not a number before the film is known. */
static double WINAPI engine_duration(IMFMediaEngineEx *face)
{
	static const union { UINT64 bits; double value; } none = {0x7ff8000000000000ull};
	return ENGINE(face)->ready ? ENGINE(face)->length : none.value;
}
static WINBOOL WINAPI engine_paused(IMFMediaEngineEx *face) { return ENGINE(face)->paused; }
static WINBOOL WINAPI engine_ended(IMFMediaEngineEx *face) { return ENGINE(face)->ended; }
static double WINAPI engine_usual_rate(IMFMediaEngineEx *face) { return ENGINE(face)->usual_rate; }
static double WINAPI engine_rate(IMFMediaEngineEx *face) { return ENGINE(face)->rate; }
static WINBOOL WINAPI engine_autoplay(IMFMediaEngineEx *face) { return ENGINE(face)->autoplay; }
static WINBOOL WINAPI engine_loop(IMFMediaEngineEx *face) { return ENGINE(face)->loop; }
static WINBOOL WINAPI engine_muted(IMFMediaEngineEx *face) { return ENGINE(face)->muted; }
static double WINAPI engine_volume(IMFMediaEngineEx *face) { return ENGINE(face)->volume; }
static double WINAPI engine_balance(IMFMediaEngineEx *face) { return ENGINE(face)->balance; }
static WINBOOL WINAPI engine_has_video(IMFMediaEngineEx *face) { return ENGINE(face)->has_video; }
static WINBOOL WINAPI engine_has_audio(IMFMediaEngineEx *face) { return ENGINE(face)->has_audio; }

#define KEEP(name, type, field, value) \
	static HRESULT WINAPI name(IMFMediaEngineEx *face, type value) \
	{ \
		const HRESULT status = enter(ENGINE(face)); \
		if (FAILED(status)) \
			return status; \
		ENGINE(face)->field = value; \
		return leave(ENGINE(face), S_OK); \
	}

KEEP(engine_set_autoplay, WINBOOL, autoplay, wanted)
KEEP(engine_set_loop, WINBOOL, loop, wanted)
KEEP(engine_set_ticks, WINBOOL, ticks, wanted)

/* ---- Moving ---- */

static HRESULT seek_to(engine *self, double place, BOOL step)
{
	const HRESULT status = enter(self);
	if (FAILED(status))
		return status;
	if (!(place >= 0))
		place = 0;
	if (self->length > 0 && place > self->length)
		place = self->length;
	self->still = place;
	self->ended = FALSE;
	/* Before the film is there the place is where it will start. */
	if (self->ready < MF_MEDIA_ENGINE_READY_HAVE_METADATA)
		return leave(self, S_OK);
	self->stepping = step;
	self->seeking = !step;
	leave(self, S_OK);
	return asked(ask(self, DO_SEEK, 0, 0, 0));
}

static HRESULT WINAPI engine_set_time(IMFMediaEngineEx *face, double place) { return seek_to(ENGINE(face), place, FALSE); }
static HRESULT WINAPI engine_set_time_ex(IMFMediaEngineEx *face, double place, MF_MEDIA_ENGINE_SEEK_MODE mode) { return seek_to(ENGINE(face), place, FALSE); }

static HRESULT WINAPI engine_play(IMFMediaEngineEx *face)
{
	engine *const self = ENGINE(face);
	const HRESULT status = enter(self);
	BOOL starts;
	if (FAILED(status))
		return status;
	starts = self->paused || self->ended;
	self->paused = FALSE;
	leave(self, S_OK);
	return !starts ? S_OK : asked(ask(self, DO_TELL, MF_MEDIA_ENGINE_EVENT_PLAY, 0, 0) && ask(self, DO_PLAY, 0, 0, 0));
}

static HRESULT WINAPI engine_pause(IMFMediaEngineEx *face)
{
	engine *const self = ENGINE(face);
	const double place = place_now(self);
	const HRESULT status = enter(self);
	BOOL stops;
	if (FAILED(status))
		return status;
	if ((stops = !self->paused))
		self->still = place;
	self->paused = TRUE;
	leave(self, S_OK);
	return stops ? asked(ask(self, DO_PAUSE, 0, 0, 0)) : S_OK;
}

static HRESULT WINAPI engine_step(IMFMediaEngineEx *face, WINBOOL forward)
{
	engine *const self = ENGINE(face);
	const double place = place_now(self);
	HRESULT status;
	if (!self->has_video || !(self->frame > 0))
		return self->shut ? MF_E_SHUTDOWN : MF_E_INVALIDREQUEST;
	return FAILED(status = engine_pause(face)) ? status : seek_to(self, forward ? place + self->frame : place - self->frame, TRUE);
}

static HRESULT WINAPI engine_set_usual_rate(IMFMediaEngineEx *face, double rate)
{
	const HRESULT status = enter(ENGINE(face));
	if (FAILED(status))
		return status;
	ENGINE(face)->usual_rate = rate;
	leave(ENGINE(face), S_OK);
	return asked(ask(ENGINE(face), DO_TELL, MF_MEDIA_ENGINE_EVENT_RATECHANGE, 0, 0));
}

static HRESULT WINAPI engine_set_rate(IMFMediaEngineEx *face, double rate)
{
	const HRESULT status = enter(ENGINE(face));
	if (FAILED(status))
		return status;
	ENGINE(face)->rate = rate;
	leave(ENGINE(face), S_OK);
	return asked(ask(ENGINE(face), DO_RATE, 0, 0, 0));
}

static WINBOOL WINAPI engine_rate_supported(IMFMediaEngineEx *face, double rate)
{
	float slowest = 0, fastest = 0;
	const double speed = rate < 0 ? -rate : rate;
	if (ENGINE(face)->shut || FAILED(IMFPMediaPlayer_GetSupportedRates(ENGINE(face)->player, rate >= 0, &slowest, &fastest)))
		return rate == 1;
	slowest = slowest < 0 ? -slowest : slowest;
	fastest = fastest < 0 ? -fastest : fastest;
	return speed >= slowest && speed <= fastest;
}

/* ---- Sound ---- */

static HRESULT WINAPI engine_set_muted(IMFMediaEngineEx *face, WINBOOL muted)
{
	engine *const self = ENGINE(face);
	const HRESULT status = enter(self);
	if (FAILED(status))
		return status;
	const BOOL quiet = self->priming, changed = !self->muted != !muted;
	self->muted = muted != FALSE;
	leave(self, S_OK);
	if (!quiet)
		IMFPMediaPlayer_SetMute(self->player, muted || self->flags & MF_MEDIA_ENGINE_FORCEMUTE);
	return !changed ? S_OK : asked(ask(self, DO_TELL, MF_MEDIA_ENGINE_EVENT_VOLUMECHANGE, 0, 0));
}

static HRESULT WINAPI engine_set_volume(IMFMediaEngineEx *face, double volume)
{
	engine *const self = ENGINE(face);
	const HRESULT status = !(volume >= 0 && volume <= 1) ? E_INVALIDARG : enter(self);
	if (FAILED(status))
		return status;
	const BOOL changed = self->volume != volume;
	self->volume = volume;
	leave(self, S_OK);
	IMFPMediaPlayer_SetVolume(self->player, (float)volume);
	return !changed ? S_OK : asked(ask(self, DO_TELL, MF_MEDIA_ENGINE_EVENT_VOLUMECHANGE, 0, 0));
}

static HRESULT WINAPI engine_set_balance(IMFMediaEngineEx *face, double balance)
{
	engine *const self = ENGINE(face);
	const HRESULT status = !(balance >= -1 && balance <= 1) ? E_INVALIDARG : enter(self);
	if (FAILED(status))
		return status;
	self->balance = balance;
	leave(self, S_OK);
	IMFPMediaPlayer_SetBalance(self->player, (float)balance);
	return asked(ask(self, DO_TELL, MF_MEDIA_ENGINE_EVENT_BALANCECHANGE, 0, 0));
}

/* ---- Pictures ---- */

static HRESULT picture_size(engine *self, BOOL square, DWORD *width, DWORD *height)
{
	HRESULT status;
	if (!width && !height)
		return E_INVALIDARG;
	if (self->shut || !self->has_video)
		return self->shut ? MF_E_SHUTDOWN : MF_E_INVALIDREQUEST;
	EnterCriticalSection(&self->picture.guard);
	status = self->picture.width ? S_OK : MF_E_INVALIDREQUEST;
	if (width)
		*width = square ? self->picture.shown : self->picture.width;
	if (height)
		*height = self->picture.height;
	LeaveCriticalSection(&self->picture.guard);
	return status;
}

static HRESULT WINAPI engine_size(IMFMediaEngineEx *face, DWORD *width, DWORD *height) { return picture_size(ENGINE(face), FALSE, width, height); }

static HRESULT WINAPI engine_aspect(IMFMediaEngineEx *face, DWORD *width, DWORD *height)
{
	DWORD wide = 0, high = 0, part, rest;
	const HRESULT status = !width || !height ? E_INVALIDARG : picture_size(ENGINE(face), TRUE, &wide, &high);
	if (FAILED(status))
		return status;
	/* In lowest terms, as 16 to 9. */
	for (part = wide, rest = high; rest;) {
		const DWORD left = part % rest;
		part = rest;
		rest = left;
	}
	*width = part ? wide / part : 0;
	*height = part ? high / part : 0;
	return S_OK;
}

static HRESULT WINAPI engine_transfer(IMFMediaEngineEx *face, IUnknown *surface, const MFVideoNormalizedRect *part, const RECT *place, const MFARGB *border)
{
	if (ENGINE(face)->shut)
		return MF_E_SHUTDOWN;
	return surface ? copy_picture(&ENGINE(face)->picture, surface, part, place, border) : E_POINTER;
}

/* Whether there is a picture the program was not told of, and its time. */
static HRESULT WINAPI engine_tick(IMFMediaEngineEx *face, LONGLONG *time)
{
	canvas *const picture = &ENGINE(face)->picture;
	HRESULT status;
	if (!time)
		return E_POINTER;
	if (ENGINE(face)->shut)
		return MF_E_SHUTDOWN;
	EnterCriticalSection(&picture->guard);
	*time = picture->any ? picture->time : MINLONGLONG;
	status = picture->fresh ? S_OK : S_FALSE;
	picture->fresh = FALSE;
	LeaveCriticalSection(&picture->guard);
	return status;
}

static HRESULT WINAPI engine_update(IMFMediaEngineEx *face, const MFVideoNormalizedRect *part, const RECT *place, const MFARGB *border)
{
	return ENGINE(face)->shut ? MF_E_SHUTDOWN : place_canvas(&ENGINE(face)->picture, part, place, border);
}

static HRESULT WINAPI engine_statistics(IMFMediaEngineEx *face, MF_MEDIA_ENGINE_STATISTIC which, PROPVARIANT *out)
{
	if (!out)
		return E_POINTER;
	PropVariantInit(out);
	if (ENGINE(face)->shut)
		return MF_E_SHUTDOWN;
	if ((unsigned)which > MF_MEDIA_ENGINE_STATISTIC_TOTAL_FRAME_DELAY)
		return E_INVALIDARG;
	out->vt = VT_UI4;
	if (which == MF_MEDIA_ENGINE_STATISTIC_FRAMES_RENDERED)
		out->ulVal = ENGINE(face)->picture.count;
	return S_OK;
}

/* ---- The streams ---- */

#define FILM(call) \
	IMFPMediaItem *const film = film_of(ENGINE(face)); \
	HRESULT status; \
	if (!film) \
		return ENGINE(face)->shut ? MF_E_SHUTDOWN : MF_E_INVALIDREQUEST; \
	status = call; \
	IMFPMediaItem_Release(film); \
	return status

static HRESULT WINAPI engine_characteristics(IMFMediaEngineEx *face, DWORD *out)
{
	if (!out)
		return E_POINTER;
	*out = 0;
	MFP_MEDIAITEM_CHARACTERISTICS characteristics = 0;
	FILM(IMFPMediaItem_GetCharacteristics(film, &characteristics); *out = characteristics);
}
static HRESULT WINAPI engine_attribute(IMFMediaEngineEx *face, REFGUID name, PROPVARIANT *out) { FILM(IMFPMediaItem_GetPresentationAttribute(film, name, out)); }
static HRESULT WINAPI engine_streams(IMFMediaEngineEx *face, DWORD *count) { FILM(count ? IMFPMediaItem_GetNumberOfStreams(film, count) : E_POINTER); }
static HRESULT WINAPI engine_stream_attribute(IMFMediaEngineEx *face, DWORD index, REFGUID name, PROPVARIANT *out)
{
	FILM(IMFPMediaItem_GetStreamAttribute(film, index, name, out));
}
static HRESULT WINAPI engine_selection(IMFMediaEngineEx *face, DWORD index, WINBOOL *chosen)
{
	FILM(chosen ? IMFPMediaItem_GetStreamSelection(film, index, chosen) : E_POINTER);
}
static HRESULT WINAPI engine_select(IMFMediaEngineEx *face, DWORD index, WINBOOL chosen) { FILM(IMFPMediaItem_SetStreamSelection(film, index, chosen)); }
static HRESULT WINAPI engine_apply_selections(IMFMediaEngineEx *face)
{
	engine *const self = ENGINE(face);
	const double place = place_now(self);
	const HRESULT entered = enter(self);
	if (FAILED(entered))
		return entered;
	self->still = place;
	leave(self, S_OK);
	FILM(IMFPMediaPlayer_SetMediaItem(self->player, film));
}
static HRESULT WINAPI engine_protected(IMFMediaEngineEx *face, WINBOOL *out)
{
	if (!out)
		return E_POINTER;
	FILM(IMFPMediaItem_IsProtected(film, out));
}

static HRESULT WINAPI engine_add_effect(IMFMediaEngineEx *face, IUnknown *effect, WINBOOL optional)
{
	return ENGINE(face)->shut ? MF_E_SHUTDOWN : IMFPMediaPlayer_InsertEffect(ENGINE(face)->player, effect, optional);
}
static HRESULT WINAPI engine_remove_effects(IMFMediaEngineEx *face)
{
	return ENGINE(face)->shut ? MF_E_SHUTDOWN : IMFPMediaPlayer_RemoveAllEffects(ENGINE(face)->player);
}

/* ---- The mark in time ---- */

static HRESULT set_marker(engine *self, double place)
{
	const HRESULT status = enter(self);
	if (FAILED(status))
		return status;
	self->marker = place;
	leave(self, S_OK);
	SetEvent(self->bell);
	return S_OK;
}
static HRESULT WINAPI engine_set_marker(IMFMediaEngineEx *face, double place) { return place >= 0 ? set_marker(ENGINE(face), place) : E_INVALIDARG; }
static HRESULT WINAPI engine_cancel_marker(IMFMediaEngineEx *face) { return set_marker(ENGINE(face), -1); }
static HRESULT WINAPI engine_marker(IMFMediaEngineEx *face, double *out)
{
	if (!out)
		return E_POINTER;
	*out = ENGINE(face)->marker < 0 ? 0 : ENGINE(face)->marker;
	return S_OK;
}

/* ---- What a flat screen and one speaker leave without a choice ---- */

static WINBOOL WINAPI engine_stereo(IMFMediaEngineEx *face) { return FALSE; }
static HRESULT WINAPI engine_packing(IMFMediaEngineEx *face, MF_MEDIA_ENGINE_S3D_PACKING_MODE *out)
{
	if (!out)
		return E_POINTER;
	*out = MF_MEDIA_ENGINE_S3D_PACKING_MODE_NONE;
	return S_OK;
}
static HRESULT WINAPI engine_set_packing(IMFMediaEngineEx *face, MF_MEDIA_ENGINE_S3D_PACKING_MODE mode)
{
	return mode == MF_MEDIA_ENGINE_S3D_PACKING_MODE_NONE ? S_OK : MF_E_UNSUPPORTED_D3D_TYPE;
}
static HRESULT WINAPI engine_stereo_output(IMFMediaEngineEx *face, MF3DVideoOutputType *out)
{
	if (!out)
		return E_POINTER;
	*out = MF3DVideoOutputType_BaseView;
	return S_OK;
}
static HRESULT WINAPI engine_set_stereo_output(IMFMediaEngineEx *face, MF3DVideoOutputType type)
{
	return type == MF3DVideoOutputType_BaseView ? S_OK : MF_E_UNSUPPORTED_D3D_TYPE;
}
/* A swap chain of the engine's own, for a program that composes its window, is not made. */
static HRESULT WINAPI engine_windowless(IMFMediaEngineEx *face, WINBOOL wanted) { return wanted ? E_NOTIMPL : S_OK; }
static HRESULT WINAPI engine_swapchain(IMFMediaEngineEx *face, HANDLE *out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return E_NOTIMPL;
}
static HRESULT WINAPI engine_mirror(IMFMediaEngineEx *face, WINBOOL wanted) { return wanted ? E_NOTIMPL : S_OK; }

#define NUMBER(get, set, field) \
	static HRESULT WINAPI get(IMFMediaEngineEx *face, UINT32 *out) \
	{ \
		if (!out) \
			return E_POINTER; \
		*out = ENGINE(face)->field; \
		return S_OK; \
	} \
	KEEP(set, UINT32, field, wanted)

NUMBER(engine_category, engine_set_category, category)
NUMBER(engine_role, engine_set_role, role)

static HRESULT WINAPI engine_real_time(IMFMediaEngineEx *face, WINBOOL *out)
{
	if (!out)
		return E_POINTER;
	*out = (ENGINE(face)->flags & MF_MEDIA_ENGINE_REAL_TIME_MODE) != 0;
	return S_OK;
}
static HRESULT WINAPI engine_set_real_time(IMFMediaEngineEx *face, WINBOOL wanted)
{
	const HRESULT status = enter(ENGINE(face));
	if (FAILED(status))
		return status;
	ENGINE(face)->flags = (ENGINE(face)->flags & ~(DWORD)MF_MEDIA_ENGINE_REAL_TIME_MODE) | (wanted ? MF_MEDIA_ENGINE_REAL_TIME_MODE : 0);
	return leave(ENGINE(face), S_OK);
}

static IMFMediaEngineExVtbl engine_table = {engine_query, engine_reference, engine_release, engine_error, engine_set_error, engine_elements,
	engine_set_source, engine_source, engine_network, engine_preload, engine_set_preload, engine_buffered, engine_load, engine_can_play, engine_ready,
	engine_seeking, engine_time, engine_set_time, engine_start_time, engine_duration, engine_paused, engine_usual_rate, engine_set_usual_rate, engine_rate,
	engine_set_rate, engine_played, engine_seekable, engine_ended, engine_autoplay, engine_set_autoplay, engine_loop, engine_set_loop, engine_play,
	engine_pause, engine_muted, engine_set_muted, engine_volume, engine_set_volume, engine_has_video, engine_has_audio, engine_size, engine_aspect,
	engine_shutdown, engine_transfer, engine_tick, engine_set_stream, engine_statistics, engine_update, engine_balance, engine_set_balance,
	engine_rate_supported, engine_step, engine_characteristics, engine_attribute, engine_streams, engine_stream_attribute, engine_selection, engine_select,
	engine_apply_selections, engine_protected, engine_add_effect, engine_add_effect, engine_remove_effects, engine_set_marker, engine_marker,
	engine_cancel_marker, engine_stereo, engine_packing, engine_set_packing, engine_stereo_output, engine_set_stereo_output, engine_windowless,
	engine_swapchain, engine_mirror, engine_category, engine_set_category, engine_role, engine_set_role, engine_real_time, engine_set_real_time,
	engine_set_time_ex, engine_set_ticks};

/* ---- A new one ---- */

/* The film goes to a window, to the surfaces the program hands over, or, without either, only its sound is played. */
HRESULT make_engine(DWORD flags, IMFAttributes *attributes, IMFMediaEngine **out)
{
	UINT64 window = 0;
	UINT32 format = 0, alpha = 0;
	engine *self;
	HANDLE thread;
	HRESULT status;
	if (!attributes || !out)
		return E_POINTER;
	*out = NULL;
	if (flags & ~(DWORD)MF_MEDIA_ENGINE_CREATEFLAGS_MASK)
		return E_INVALIDARG;
	if (!(self = grab(sizeof *self)))
		return E_OUTOFMEMORY;
	if (FAILED(status = IMFAttributes_GetUnknown(attributes, &MF_MEDIA_ENGINE_CALLBACK, &IID_IMFMediaEngineNotify, (void **)&self->callback))) {
		drop(self);
		return status;
	}
	IMFAttributes_GetUnknown(attributes, &MF_MEDIA_ENGINE_EXTENSION, &IID_IMFMediaEngineExtension, (void **)&self->extension);
	IMFAttributes_GetUINT64(attributes, &MF_MEDIA_ENGINE_PLAYBACK_HWND, &window);
	IMFAttributes_GetUINT32(attributes, &MF_MEDIA_ENGINE_VIDEO_OUTPUT_FORMAT, &format);
	IMFAttributes_GetUINT32(attributes, &MF_MEDIA_ENGINE_STREAM_CONTAINS_ALPHA_CHANNEL, &alpha);
	IMFAttributes_GetUINT32(attributes, &MF_MEDIA_ENGINE_AUDIO_CATEGORY, &self->category);
	IMFAttributes_GetUINT32(attributes, &MF_MEDIA_ENGINE_AUDIO_ENDPOINT_ROLE, &self->role);
	self->face.lpVtbl = &engine_table;
	self->listener.lpVtbl = &listener_table;
	self->taker.lpVtbl = &taker_table;
	self->references = self->uses = 1;
	self->flags = flags;
	self->shows = !(flags & MF_MEDIA_ENGINE_AUDIOONLY) && (window || format);
	self->paused = self->ticks = TRUE;
	self->rate = self->usual_rate = self->volume = 1;
	self->marker = -1;
	self->preload = MF_MEDIA_ENGINE_PRELOAD_MISSING;
	InitializeCriticalSection(&self->guard);
	make_canvas(&self->picture, (HWND)(ULONG_PTR)window, alpha != 0);
	self->bell = CreateEventW(NULL, FALSE, FALSE, NULL);
	self->closing = CreateEventW(NULL, TRUE, FALSE, NULL);
	status = !self->bell || !self->closing ? E_OUTOFMEMORY : MFPCreateMediaPlayer(NULL, FALSE, MFP_OPTION_FREE_THREADED_CALLBACK, &self->listener, NULL, &self->player);
	if (SUCCEEDED(status)) {
		hold_engine(self);
		if ((thread = CreateThread(NULL, 0, work, self, 0, NULL)))
			CloseHandle(thread);
		else {
			leave_engine(self);
			IMFPMediaPlayer_Shutdown(self->player);
			status = E_OUTOFMEMORY;
		}
	}
	if (FAILED(status)) {
		leave_engine(self);
		return status;
	}
	*out = (IMFMediaEngine *)&self->face;
	return S_OK;
}
