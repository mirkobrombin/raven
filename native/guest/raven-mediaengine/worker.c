/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The thread of an engine: it opens the film, moves the player and tells the program, one thing after the other. */
#include "engine.h"

enum { TICK = 250 };

static const GUID by_time;

BOOL ask(engine *self, deed what, DWORD number, DWORD_PTR first, DWORD second)
{
	job *const added = grab(sizeof *added);
	if (!added)
		return FALSE;
	*added = (job){NULL, what, number, first, second};
	EnterCriticalSection(&self->guard);
	if (self->last)
		self->last->next = added;
	else
		self->jobs = added;
	self->last = added;
	LeaveCriticalSection(&self->guard);
	SetEvent(self->bell);
	return TRUE;
}

static BOOL take(engine *self, job *out)
{
	job *first;
	EnterCriticalSection(&self->guard);
	if ((first = self->jobs) && !(self->jobs = first->next))
		self->last = NULL;
	LeaveCriticalSection(&self->guard);
	if (!first)
		return FALSE;
	*out = *first;
	drop(first);
	return TRUE;
}

static void tell(engine *self, DWORD event, DWORD_PTR first, DWORD second)
{
	if (!self->shut)
		IMFMediaEngineNotify_EventNotify(self->callback, event, first, second);
}

static LONGLONG units(double seconds) { return (LONGLONG)(seconds * 10000000.0 + 0.5); }

/* ---- Opening ---- */

typedef struct {
	IMFAsyncCallback face;
	LONG references;
	HANDLE done;
	IMFAsyncResult *result;
} opened;

static HRESULT WINAPI opened_query(IMFAsyncCallback *face, REFIID iid, void **out)
{
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IMFAsyncCallback) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMFAsyncCallback_AddRef(face);
	return S_OK;
}
static ULONG WINAPI opened_reference(IMFAsyncCallback *face) { return InterlockedIncrement(&((opened *)face)->references); }
static ULONG WINAPI opened_release(IMFAsyncCallback *face)
{
	opened *const self = (opened *)face;
	const LONG left = InterlockedDecrement(&self->references);
	if (left)
		return left;
	if (self->result)
		IMFAsyncResult_Release(self->result);
	CloseHandle(self->done);
	drop(self);
	return 0;
}
static HRESULT WINAPI opened_parameters(IMFAsyncCallback *face, DWORD *flags, DWORD *queue) { return E_NOTIMPL; }
static HRESULT WINAPI opened_invoke(IMFAsyncCallback *face, IMFAsyncResult *result)
{
	opened *const self = (opened *)face;
	self->result = result;
	IMFAsyncResult_AddRef(result);
	SetEvent(self->done);
	return S_OK;
}
static IMFAsyncCallbackVtbl opened_table = {opened_query, opened_reference, opened_release, opened_parameters, opened_invoke};

/* What the program's own opener makes of an address, or NULL. */
static IUnknown *from_extension(engine *self, BSTR url)
{
	IUnknown *made = NULL, *cookie = NULL;
	opened *wait;
	if (!self->extension || !(wait = grab(sizeof *wait)))
		return NULL;
	wait->face.lpVtbl = &opened_table;
	wait->references = 1;
	wait->done = CreateEventW(NULL, TRUE, FALSE, NULL);
	if (SUCCEEDED(IMFMediaEngineExtension_BeginCreateObject(self->extension, url, NULL, MF_OBJECT_MEDIASOURCE, &cookie, &wait->face, NULL))) {
		const HANDLE either[2] = {wait->done, self->closing};
		if (WaitForMultipleObjects(2, either, FALSE, INFINITE) == WAIT_OBJECT_0)
			IMFMediaEngineExtension_EndCreateObject(self->extension, wait->result, &made);
		else if (cookie)
			IMFMediaEngineExtension_CancelObjectCreation(self->extension, cookie);
		if (cookie)
			IUnknown_Release(cookie);
	}
	IMFAsyncCallback_Release(&wait->face);
	return made;
}

static HRESULT open_url(engine *self, BSTR url, IMFPMediaItem **out)
{
	IUnknown *const made = from_extension(self, url);
	HRESULT status;
	if (!made)
		return IMFPMediaPlayer_CreateMediaItemFromURL(self->player, url, TRUE, 0, out);
	status = IMFPMediaPlayer_CreateMediaItemFromObject(self->player, made, TRUE, 0, out);
	IUnknown_Release(made);
	return status;
}

/* The first of the program's choices that can be opened. */
static HRESULT open_film(engine *self, IMFPMediaItem **out)
{
	IMFMediaEngineSrcElements *choices;
	IMFByteStream *stream;
	BSTR url = NULL;
	HRESULT status = MF_E_UNSUPPORTED_BYTESTREAM_TYPE;
	EnterCriticalSection(&self->guard);
	if ((choices = self->choices))
		IMFMediaEngineSrcElements_AddRef(choices);
	if ((stream = self->stream))
		IMFByteStream_AddRef(stream);
	if (self->url)
		url = SysAllocString(self->url);
	LeaveCriticalSection(&self->guard);
	if (stream) {
		status = IMFPMediaPlayer_CreateMediaItemFromObject(self->player, (IUnknown *)stream, TRUE, 0, out);
		IMFByteStream_Release(stream);
	} else if (url)
		status = open_url(self, url, out);
	else if (choices)
		for (DWORD index = 0, count = IMFMediaEngineSrcElements_GetLength(choices); index < count && FAILED(status); ++index) {
			BSTR each = NULL;
			if (SUCCEEDED(IMFMediaEngineSrcElements_GetURL(choices, index, &each)) && each && SUCCEEDED(status = open_url(self, each, out))) {
				EnterCriticalSection(&self->guard);
				self->url = each;
				LeaveCriticalSection(&self->guard);
				each = NULL;
			}
			SysFreeString(each);
		}
	if (choices)
		IMFMediaEngineSrcElements_Release(choices);
	SysFreeString(url);
	return status;
}

/* A sink that hands over each picture when it is due, as rows of blue, green and red. */
static HRESULT make_taker(engine *self, IMFActivate **out)
{
	IMFMediaType *type;
	HRESULT status = MFCreateMediaType(&type);
	if (FAILED(status))
		return status;
	IMFMediaType_SetGUID(type, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
	IMFMediaType_SetGUID(type, &MF_MT_SUBTYPE, self->picture.alpha ? &MFVideoFormat_ARGB32 : &MFVideoFormat_RGB32);
	status = MFCreateSampleGrabberSinkActivate(type, &self->taker, out);
	IMFMediaType_Release(type);
	return status;
}

static BOOL two_numbers(IMFPMediaItem *film, DWORD index, REFGUID name, UINT32 *first, UINT32 *second)
{
	PROPVARIANT value;
	PropVariantInit(&value);
	const BOOL known = SUCCEEDED(IMFPMediaItem_GetStreamAttribute(film, index, name, &value)) && value.vt == VT_UI8;
	if (known) {
		*first = value.uhVal.HighPart;
		*second = value.uhVal.LowPart;
	}
	PropVariantClear(&value);
	return known;
}

/* The first stream of pictures goes to the program's window or surface. */
static HRESULT add_pictures(engine *self, IMFPMediaItem *film)
{
	DWORD count = 0;
	WINBOOL any = FALSE, chosen = FALSE;
	IMFPMediaItem_HasVideo(film, &any, &chosen);
	if (!any || !chosen || !self->shows)
		return S_OK;
	IMFPMediaItem_GetNumberOfStreams(film, &count);
	for (DWORD index = 0; index < count; ++index) {
		UINT32 width = 0, height = 0, wide = 1, high = 1, rate = 0, scale = 0;
		IMFActivate *taker;
		HRESULT status;
		if (!two_numbers(film, index, &MF_MT_FRAME_SIZE, &width, &height) || !width || !height)
			continue;
		if (!two_numbers(film, index, &MF_MT_PIXEL_ASPECT_RATIO, &wide, &high) || !wide || !high)
			wide = high = 1;
		if (two_numbers(film, index, &MF_MT_FRAME_RATE, &rate, &scale) && rate)
			self->frame = (double)scale / rate;
		if (FAILED(status = size_canvas(&self->picture, width, height, (UINT32)((UINT64)width * wide / high))) || FAILED(status = make_taker(self, &taker)))
			return status;
		status = IMFPMediaItem_SetStreamSink(film, index, (IUnknown *)taker);
		IMFActivate_Release(taker);
		self->has_video = SUCCEEDED(status);
		return status;
	}
	return S_OK;
}

static void fail(engine *self, MF_MEDIA_ENGINE_ERR error, HRESULT cause)
{
	EnterCriticalSection(&self->guard);
	self->error = error;
	self->cause = cause;
	self->network = self->ready ? MF_MEDIA_ENGINE_NETWORK_IDLE : MF_MEDIA_ENGINE_NETWORK_NO_SOURCE;
	self->waiting = self->priming = self->seeking = FALSE;
	LeaveCriticalSection(&self->guard);
	tell(self, MF_MEDIA_ENGINE_EVENT_ERROR, error, (DWORD)cause);
}

/* The film before goes, with all that was known of it. */
static void unload(engine *self)
{
	IMFPMediaItem *before;
	EnterCriticalSection(&self->guard);
	before = self->item;
	self->item = NULL;
	self->error = MF_MEDIA_ENGINE_ERR_NOERROR;
	self->cause = S_OK;
	self->ready = MF_MEDIA_ENGINE_READY_HAVE_NOTHING;
	self->ended = self->seeking = self->priming = self->primed = self->waiting = self->has_video = self->has_audio = FALSE;
	self->still = self->length = 0;
	LeaveCriticalSection(&self->guard);
	if (!before)
		return;
	IMFPMediaPlayer_ClearMediaItem(self->player);
	IMFPMediaItem_Release(before);
	size_canvas(&self->picture, 0, 0, 0);
	tell(self, MF_MEDIA_ENGINE_EVENT_ABORT, 0, 0);
	tell(self, MF_MEDIA_ENGINE_EVENT_EMPTIED, 0, 0);
}

/* A program that reads its own state in turns says when it stands still, by setting the event it is given. */
static void wait_for_program(engine *self)
{
	const HANDLE stable = self->flags & MF_MEDIA_ENGINE_WAITFORSTABLE_STATE ? CreateEventW(NULL, TRUE, FALSE, NULL) : NULL;
	const HANDLE either[2] = {stable, self->closing};
	if (!stable)
		return;
	tell(self, MF_MEDIA_ENGINE_EVENT_NOTIFYSTABLESTATE, (DWORD_PTR)stable, 0);
	WaitForMultipleObjects(2, either, FALSE, INFINITE);
	CloseHandle(stable);
}

static void load(engine *self)
{
	IMFPMediaItem *film = NULL;
	PROPVARIANT length;
	WINBOOL any = FALSE, chosen = FALSE;
	HRESULT status;
	unload(self);
	if (!self->url && !self->stream && !self->choices) {
		self->network = MF_MEDIA_ENGINE_NETWORK_EMPTY;
		return;
	}
	self->network = MF_MEDIA_ENGINE_NETWORK_LOADING;
	wait_for_program(self);
	if (self->shut)
		return;
	tell(self, MF_MEDIA_ENGINE_EVENT_LOADSTART, 0, 0);
	if (SUCCEEDED(status = open_film(self, &film)) && SUCCEEDED(status = add_pictures(self, film))) {
		IMFPMediaItem_HasAudio(film, &any, &chosen);
		self->has_audio = any;
		PropVariantInit(&length);
		self->length = SUCCEEDED(IMFPMediaItem_GetDuration(film, &by_time, &length)) && length.vt == VT_UI8 ? (double)length.hVal.QuadPart / 10000000.0 : 0;
		self->item = film;
		if (SUCCEEDED(status = IMFPMediaPlayer_SetMediaItem(self->player, film)))
			return;
		self->item = NULL;
	}
	if (film)
		IMFPMediaItem_Release(film);
	self->has_video = self->has_audio = FALSE;
	fail(self, MF_MEDIA_ENGINE_ERR_SRC_NOT_SUPPORTED, status);
}

/* ---- Moving ---- */

static void silence(engine *self, BOOL on) { IMFPMediaPlayer_SetMute(self->player, on || self->muted || self->flags & MF_MEDIA_ENGINE_FORCEMUTE); }

static void move_player(engine *self, double place)
{
	PROPVARIANT value;
	PropVariantInit(&value);
	value.vt = VT_I8;
	value.hVal.QuadPart = units(place);
	IMFPMediaPlayer_SetPosition(self->player, &by_time, &value);
}

double place_now(engine *self)
{
	PROPVARIANT value;
	double still;
	EnterCriticalSection(&self->guard);
	still = self->still;
	const BOOL stands = self->shut || !self->item || self->paused || self->ended || self->waiting || self->seeking;
	LeaveCriticalSection(&self->guard);
	PropVariantInit(&value);
	if (stands || FAILED(IMFPMediaPlayer_GetPosition(self->player, &by_time, &value)) || value.vt != VT_UI8)
		return still;
	return (double)value.hVal.QuadPart / 10000000.0;
}

/* From here on a picture counts once the player has started at the place. */
static void await(engine *self, double place, BOOL silent)
{
	EnterCriticalSection(&self->guard);
	self->still = place;
	self->target = units(place);
	self->landed = FALSE;
	self->waiting = TRUE;
	self->priming = silent;
	self->ended = self->primed = self->settled = FALSE;
	LeaveCriticalSection(&self->guard);
	silence(self, silent);
}

/* The place asked for is there to be seen or heard. */
static void arrived(engine *self)
{
	const BOOL first = self->ready < MF_MEDIA_ENGINE_READY_HAVE_CURRENT_DATA, sought = self->seeking, stepped = self->stepping;
	if (self->priming) {
		IMFPMediaPlayer_Pause(self->player);
		silence(self, FALSE);
		self->primed = TRUE;
	}
	EnterCriticalSection(&self->guard);
	self->waiting = self->priming = self->seeking = self->stepping = FALSE;
	self->ready = MF_MEDIA_ENGINE_READY_HAVE_ENOUGH_DATA;
	self->network = MF_MEDIA_ENGINE_NETWORK_IDLE;
	LeaveCriticalSection(&self->guard);
	if (first) {
		if (self->has_video)
			tell(self, MF_MEDIA_ENGINE_EVENT_FIRSTFRAMEREADY, 0, 0);
		tell(self, MF_MEDIA_ENGINE_EVENT_LOADEDDATA, 0, 0);
		tell(self, MF_MEDIA_ENGINE_EVENT_CANPLAY, 0, 0);
		tell(self, MF_MEDIA_ENGINE_EVENT_CANPLAYTHROUGH, 0, 0);
	}
	if (stepped)
		tell(self, MF_MEDIA_ENGINE_EVENT_FRAMESTEPCOMPLETED, 0, 0);
	else if (sought)
		tell(self, MF_MEDIA_ENGINE_EVENT_SEEKED, 0, 0);
	if (sought || stepped)
		tell(self, MF_MEDIA_ENGINE_EVENT_TIMEUPDATE, 0, 0);
	if (!self->paused)
		tell(self, MF_MEDIA_ENGINE_EVENT_PLAYING, 0, 0);
}

static void play(engine *self)
{
	if (!self->item || self->ready < MF_MEDIA_ENGINE_READY_HAVE_METADATA || self->paused)
		return;
	if (self->waiting) {
		/* The player runs already. */
		self->priming = self->settled = FALSE;
		silence(self, FALSE);
		return;
	}
	const BOOL move = self->primed || self->ended;
	await(self, self->ended ? 0 : self->still, FALSE);
	if (move)
		move_player(self, self->still);
	else
		self->landed = TRUE;
	IMFPMediaPlayer_Play(self->player);
}

static void halt(engine *self)
{
	/* A seek that is under way ends without sound. */
	if (self->item && self->waiting) {
		self->priming = TRUE;
		silence(self, TRUE);
	} else if (self->item && self->ready > MF_MEDIA_ENGINE_READY_HAVE_METADATA && !self->ended)
		IMFPMediaPlayer_Pause(self->player);
	tell(self, MF_MEDIA_ENGINE_EVENT_TIMEUPDATE, 0, 0);
	tell(self, MF_MEDIA_ENGINE_EVENT_PAUSE, 0, 0);
}

static void seek(engine *self)
{
	MFP_MEDIAPLAYER_STATE state = MFP_MEDIAPLAYER_STATE_EMPTY;
	double place;
	if (!self->item || self->ready < MF_MEDIA_ENGINE_READY_HAVE_METADATA)
		return;
	EnterCriticalSection(&self->guard);
	place = self->still;
	LeaveCriticalSection(&self->guard);
	if (!self->stepping)
		tell(self, MF_MEDIA_ENGINE_EVENT_SEEKING, 0, 0);
	await(self, place, self->paused && self->has_video);
	IMFPMediaPlayer_GetState(self->player, &state);
	move_player(self, place);
	if (self->priming || (!self->paused && state == MFP_MEDIAPLAYER_STATE_STOPPED))
		IMFPMediaPlayer_Play(self->player);
	else if (self->paused) {
		/* A pause the player has not come to yet does not hold after a move. */
		if (state == MFP_MEDIAPLAYER_STATE_PLAYING)
			IMFPMediaPlayer_Pause(self->player);
		self->primed = TRUE;
		arrived(self);
	}
}

/* ---- What the player says ---- */

static void film_ready(engine *self)
{
	/* The same film with other streams chosen goes on where it was. */
	const BOOL again = self->ready != MF_MEDIA_ENGINE_READY_HAVE_NOTHING, starts = !again && self->autoplay && self->paused;
	EnterCriticalSection(&self->guard);
	if (!again)
		self->ready = MF_MEDIA_ENGINE_READY_HAVE_METADATA;
	if (starts)
		self->paused = FALSE;
	LeaveCriticalSection(&self->guard);
	if (!again) {
		tell(self, MF_MEDIA_ENGINE_EVENT_DURATIONCHANGE, 0, 0);
		tell(self, MF_MEDIA_ENGINE_EVENT_LOADEDMETADATA, 0, 0);
	}
	if (starts)
		tell(self, MF_MEDIA_ENGINE_EVENT_PLAY, 0, 0);
	if (self->rate != 1 && self->rate != 0)
		IMFPMediaPlayer_SetRate(self->player, (float)self->rate);
	await(self, self->still, self->paused);
	if (self->still > 0)
		move_player(self, self->still);
	if (self->paused && !self->has_video) {
		/* Sound alone is not heard before it plays. */
		self->priming = FALSE;
		silence(self, FALSE);
		self->primed = TRUE;
		arrived(self);
	} else
		IMFPMediaPlayer_Play(self->player);
}

static void film_ended(engine *self)
{
	/* No picture covers a place at the very end, which shows the last one. */
	if (self->waiting) {
		paint_canvas(&self->picture);
		arrived(self);
	}
	if (self->paused) {
		self->primed = TRUE;
		return;
	}
	if (self->loop) {
		EnterCriticalSection(&self->guard);
		self->seeking = TRUE;
		self->still = 0;
		LeaveCriticalSection(&self->guard);
		seek(self);
		return;
	}
	EnterCriticalSection(&self->guard);
	self->ended = TRUE;
	self->still = self->length;
	LeaveCriticalSection(&self->guard);
	tell(self, MF_MEDIA_ENGINE_EVENT_TIMEUPDATE, 0, 0);
	tell(self, MF_MEDIA_ENGINE_EVENT_ENDED, 0, 0);
}

/* `film` tells the item the player speaks of, which an error alone has none of. */
static void hear(engine *self, MFP_EVENT_TYPE type, DWORD_PTR film, HRESULT status)
{
	/* What is still said of a film before this one. */
	if (!self->item || (type != MFP_EVENT_TYPE_ERROR && film != (DWORD_PTR)self->item))
		return;
	/* The film came to its end before the pause did, which leaves it standing as well. */
	if (type == MFP_EVENT_TYPE_PAUSE && status == MF_E_SESSION_PAUSEWHILESTOPPED)
		return;
	if (FAILED(status) && type != MFP_EVENT_TYPE_RATE_SET) {
		const BOOL opened = self->ready >= MF_MEDIA_ENGINE_READY_HAVE_METADATA;
		/* A film whose way to the window or the speaker cannot be made is one that cannot be played. */
		fail(self, opened ? MF_MEDIA_ENGINE_ERR_DECODE : MF_MEDIA_ENGINE_ERR_SRC_NOT_SUPPORTED, status);
	} else if (type == MFP_EVENT_TYPE_MEDIAITEM_SET)
		film_ready(self);
	else if (type == MFP_EVENT_TYPE_PLAYBACK_ENDED)
		film_ended(self);
	else if (self->waiting && !self->has_video && (type == MFP_EVENT_TYPE_PLAY || type == MFP_EVENT_TYPE_POSITION_SET))
		arrived(self);
}

static HRESULT WINAPI listener_query(IMFPMediaPlayerCallback *face, REFIID iid, void **out)
{
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IMFPMediaPlayerCallback) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMFPMediaPlayerCallback_AddRef(face);
	return S_OK;
}
static ULONG WINAPI listener_reference(IMFPMediaPlayerCallback *face)
{
	hold_engine(CONTAINING_RECORD(face, engine, listener));
	return 2;
}
static ULONG WINAPI listener_release(IMFPMediaPlayerCallback *face)
{
	leave_engine(CONTAINING_RECORD(face, engine, listener));
	return 1;
}
static void WINAPI listener_told(IMFPMediaPlayerCallback *face, MFP_EVENT_HEADER *event)
{
	const MFP_EVENT_TYPE type = event->eEventType;
	const IMFPMediaItem *film = NULL;
	if (type == MFP_EVENT_TYPE_MF)
		film = ((const MFP_MF_EVENT *)event)->pMediaItem;
	else if (type != MFP_EVENT_TYPE_ERROR && type != MFP_EVENT_TYPE_ACQUIRE_USER_CREDENTIAL)
		/* All the others name their item right after the header. */
		film = ((const MFP_PLAY_EVENT *)event)->pMediaItem;
	ask(CONTAINING_RECORD(face, engine, listener), DO_HEAR, type, (DWORD_PTR)film, (DWORD)event->hrEvent);
}
IMFPMediaPlayerCallbackVtbl listener_table = {listener_query, listener_reference, listener_release, listener_told};

/* ---- What the sink hands over ---- */

#define FROM_TAKER(face) CONTAINING_RECORD(face, engine, taker)

static HRESULT WINAPI taker_query(IMFSampleGrabberSinkCallback *face, REFIID iid, void **out)
{
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IMFClockStateSink) || IsEqualIID(iid, &IID_IMFSampleGrabberSinkCallback) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMFSampleGrabberSinkCallback_AddRef(face);
	return S_OK;
}
static ULONG WINAPI taker_reference(IMFSampleGrabberSinkCallback *face)
{
	hold_engine(FROM_TAKER(face));
	return 2;
}
static ULONG WINAPI taker_release(IMFSampleGrabberSinkCallback *face)
{
	leave_engine(FROM_TAKER(face));
	return 1;
}
static HRESULT WINAPI taker_start(IMFSampleGrabberSinkCallback *face, MFTIME moment, LONGLONG offset)
{
	engine *const self = FROM_TAKER(face);
	EnterCriticalSection(&self->guard);
	if (offset == self->target)
		self->landed = TRUE;
	LeaveCriticalSection(&self->guard);
	return S_OK;
}
static HRESULT WINAPI taker_moment(IMFSampleGrabberSinkCallback *face, MFTIME moment) { return S_OK; }
static HRESULT WINAPI taker_rate(IMFSampleGrabberSinkCallback *face, MFTIME moment, float rate) { return S_OK; }
static HRESULT WINAPI taker_clock(IMFSampleGrabberSinkCallback *face, IMFPresentationClock *clock) { return S_OK; }
static HRESULT WINAPI taker_picture(IMFSampleGrabberSinkCallback *face, REFGUID major, DWORD flags, LONGLONG time, LONGLONG length, const BYTE *bytes,
	DWORD size)
{
	engine *const self = FROM_TAKER(face);
	/* The film may start at a picture before the place: the one asked for is on the screen there. */
	EnterCriticalSection(&self->guard);
	const BOOL reached = !self->waiting || (self->landed && (time >= self->target || time + length > self->target));
	const BOOL wanted = !self->shut && !self->settled && (reached || self->landed), first = wanted && reached && self->waiting;
	if (first)
		self->settled = self->priming;
	LeaveCriticalSection(&self->guard);
	if (!wanted)
		return S_OK;
	put_picture(&self->picture, bytes, size, time);
	if (!reached)
		return S_OK;
	paint_canvas(&self->picture);
	if (first)
		ask(self, DO_PICTURE, 0, 0, 0);
	return S_OK;
}
static HRESULT WINAPI taker_end(IMFSampleGrabberSinkCallback *face) { return S_OK; }
IMFSampleGrabberSinkCallbackVtbl taker_table = {taker_query, taker_reference, taker_release, taker_start, taker_moment, taker_moment, taker_moment,
	taker_rate, taker_clock, taker_picture, taker_end};

/* ---- The thread ---- */

static BOOL loads_again(engine *self)
{
	BOOL again = FALSE;
	EnterCriticalSection(&self->guard);
	for (const job *each = self->jobs; each; each = each->next)
		again |= each->what == DO_LOAD;
	LeaveCriticalSection(&self->guard);
	return again;
}

static void carry_out(engine *self, const job *wanted)
{
	switch (wanted->what) {
	case DO_LOAD:
		if (!loads_again(self))
			load(self);
		return;
	case DO_PLAY:
		play(self);
		return;
	case DO_PAUSE:
		halt(self);
		return;
	case DO_SEEK:
		seek(self);
		return;
	case DO_RATE:
		if (self->item && self->rate != 0)
			IMFPMediaPlayer_SetRate(self->player, (float)self->rate);
		tell(self, MF_MEDIA_ENGINE_EVENT_RATECHANGE, 0, 0);
		return;
	case DO_PICTURE:
		if (self->waiting && self->landed)
			arrived(self);
		return;
	case DO_TELL:
		tell(self, wanted->number, wanted->first, wanted->second);
		return;
	case DO_HEAR:
		hear(self, wanted->number, wanted->first, (HRESULT)wanted->second);
		return;
	}
}

/* While the film runs the program hears of its place four times a second, and once of the place it marked. */
static void tick(engine *self, DWORD *last)
{
	const double place = place_now(self);
	EnterCriticalSection(&self->guard);
	const BOOL marked = self->marker >= 0 && place >= self->marker;
	if (marked)
		self->marker = -1;
	LeaveCriticalSection(&self->guard);
	if (marked)
		tell(self, MF_MEDIA_ENGINE_EVENT_TIMELINE_MARKER, 0, 0);
	if (self->ticks && GetTickCount() - *last >= TICK) {
		*last = GetTickCount();
		tell(self, MF_MEDIA_ENGINE_EVENT_TIMEUPDATE, 0, 0);
	}
}

DWORD WINAPI work(void *parameter)
{
	engine *const self = parameter;
	const HRESULT com = CoInitializeEx(NULL, COINIT_MULTITHREADED);
	const HANDLE either[2] = {self->bell, self->closing};
	DWORD last = GetTickCount();
	job next;
	while (!self->shut) {
		const BOOL runs = self->item && !self->paused && !self->ended && !self->waiting;
		WaitForMultipleObjects(2, either, FALSE, !runs ? INFINITE : self->marker >= 0 ? 10 : TICK);
		while (!self->shut && take(self, &next))
			carry_out(self, &next);
		if (!self->shut && self->item && !self->paused && !self->ended && !self->waiting)
			tick(self, &last);
	}
	IMFPMediaPlayer_Shutdown(self->player);
	while (take(self, &next))
		;
	/* The film holds the sink, which holds the engine. */
	EnterCriticalSection(&self->guard);
	IMFPMediaItem *const film = self->item;
	self->item = NULL;
	LeaveCriticalSection(&self->guard);
	if (film)
		IMFPMediaItem_Release(film);
	if (SUCCEEDED(com))
		CoUninitialize();
	leave_engine(self);
	return 0;
}
