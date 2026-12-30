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

/* A film the session may still play: it is kept, and its source open, until the session has carried out the change that takes it away. */
typedef struct leaving {
	struct leaving *next;
	item *film;
	UINT until;
} leaving;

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
	leaving *leaving;
	/* The changes of topology the session was asked for, and those it has carried out or refused. */
	UINT changes, changed;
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

static HRESULT fit_video(player *self)
{
	IMFVideoDisplayControl *const control = display(self);
	RECT area;
	if (!control)
		return MF_E_INVALIDREQUEST;
	if (self->video && GetClientRect(self->video, &area))
		IMFVideoDisplayControl_SetVideoPosition(control, &self->part, &area);
	IMFVideoDisplayControl_SetAspectRatioMode(control, self->aspect);
	IMFVideoDisplayControl_SetBorderColor(control, self->border);
	IMFVideoDisplayControl_Release(control);
	return S_OK;
}

/* ---- What the session is asked for ---- */

static void expect(player *self, deed what)
{
	if (self->waiting < ARRAYSIZE(self->asked))
		self->asked[self->waiting++] = what;
}

static deed answered(player *self)
{
	const deed what = self->waiting ? self->asked[0] : DO_NOTHING;
	if (self->waiting)
		MoveMemory(self->asked, self->asked + 1, --self->waiting * sizeof *self->asked);
	return what;
}

static HRESULT start(player *self, deed what)
{
	PROPVARIANT from;
	HRESULT status;
	PropVariantInit(&from);
	if (self->place >= 0) {
		from.vt = VT_I8;
		from.hVal.QuadPart = self->place;
	}
	expect(self, what);
	if (FAILED(status = IMFMediaSession_Start(self->session, &GUID_NULL, &from)))
		--self->waiting;
	else
		self->place = -1;
	return status;
}

static HRESULT halt(player *self, deed what)
{
	HRESULT status;
	expect(self, what);
	status = what == DO_STOP ? IMFMediaSession_Stop(self->session) : IMFMediaSession_Pause(self->session);
	if (FAILED(status))
		--self->waiting;
	return status;
}

/* ---- The way from a stream to what shows it ---- */

static HRESULT add_source(item *from, IMFStreamDescriptor *stream, IMFTopology *to, IMFTopologyNode **out)
{
	HRESULT status = MFCreateTopologyNode(MF_TOPOLOGY_SOURCESTREAM_NODE, out);
	if (FAILED(status))
		return status;
	IMFTopologyNode_SetUnknown(*out, &MF_TOPONODE_SOURCE, (IUnknown *)from->source);
	IMFTopologyNode_SetUnknown(*out, &MF_TOPONODE_PRESENTATION_DESCRIPTOR, (IUnknown *)from->streams);
	IMFTopologyNode_SetUnknown(*out, &MF_TOPONODE_STREAM_DESCRIPTOR, (IUnknown *)stream);
	if (from->start)
		IMFTopologyNode_SetUINT64(*out, &MF_TOPONODE_MEDIASTART, from->start);
	if (from->stop)
		IMFTopologyNode_SetUINT64(*out, &MF_TOPONODE_MEDIASTOP, from->stop);
	return IMFTopology_AddNode(to, *out);
}

static HRESULT sink_of(player *self, IUnknown *chosen, BOOL video, IUnknown **out)
{
	IMFMediaSink *sink;
	IMFStreamSink *stream;
	HRESULT status;
	if (!chosen)
		return video ? MFCreateVideoRendererActivate(self->video, (IMFActivate **)out) : MFCreateAudioRendererActivate((IMFActivate **)out);
	if (SUCCEEDED(IUnknown_QueryInterface(chosen, &IID_IMFActivate, (void **)out)) || SUCCEEDED(IUnknown_QueryInterface(chosen, &IID_IMFStreamSink, (void **)out)))
		return S_OK;
	if (FAILED(status = IUnknown_QueryInterface(chosen, &IID_IMFMediaSink, (void **)&sink)))
		return status;
	if (SUCCEEDED(status = IMFMediaSink_GetStreamSinkByIndex(sink, 0, &stream)))
		*out = (IUnknown *)stream;
	IMFMediaSink_Release(sink);
	return status;
}

/* What an effect works on shows from its category, or from the formats it takes. */
static BOOL suits(IUnknown *object, BOOL video)
{
	IMFAttributes *attributes;
	IMFTransform *transform;
	IMFMediaType *type;
	GUID kind = GUID_NULL;
	BOOL suited = video;
	if (SUCCEEDED(IUnknown_QueryInterface(object, &IID_IMFActivate, (void **)&attributes))) {
		if (SUCCEEDED(IMFAttributes_GetGUID(attributes, &MF_TRANSFORM_CATEGORY_Attribute, &kind)))
			suited = IsEqualGUID(&kind, &MFT_CATEGORY_AUDIO_EFFECT) ? !video : video;
		IMFAttributes_Release(attributes);
	} else if (SUCCEEDED(IUnknown_QueryInterface(object, &IID_IMFTransform, (void **)&transform))) {
		if (SUCCEEDED(IMFTransform_GetInputAvailableType(transform, 0, 0, &type))) {
			if (SUCCEEDED(IMFMediaType_GetMajorType(type, &kind)))
				suited = IsEqualGUID(&kind, video ? &MFMediaType_Video : &MFMediaType_Audio);
			IMFMediaType_Release(type);
		}
		IMFTransform_Release(transform);
	}
	return suited;
}

static HRESULT add_effects(player *self, BOOL video, IMFTopology *to, IMFTopologyNode **last)
{
	HRESULT status = S_OK;
	for (int index = 0; index < EFFECTS && SUCCEEDED(status) && self->effects[index].object; ++index) {
		IMFTopologyNode *node;
		if (!suits(self->effects[index].object, video) || FAILED(status = MFCreateTopologyNode(MF_TOPOLOGY_TRANSFORM_NODE, &node)))
			continue;
		if (self->effects[index].optional)
			IMFTopologyNode_SetUINT32(node, &MF_TOPONODE_CONNECT_METHOD, MF_CONNECT_AS_OPTIONAL);
		if (SUCCEEDED(status = IMFTopologyNode_SetObject(node, self->effects[index].object)) && SUCCEEDED(status = IMFTopology_AddNode(to, node)))
			status = IMFTopologyNode_ConnectOutput(*last, 0, node, 0);
		IMFTopologyNode_Release(*last);
		*last = node;
	}
	return status;
}

static HRESULT add_stream(player *self, item *from, DWORD index, IMFTopology *to)
{
	IMFStreamDescriptor *stream = NULL;
	IMFTopologyNode *last = NULL, *end = NULL;
	IUnknown *sink = NULL;
	GUID major;
	BOOL selected, video;
	HRESULT status;
	if (!stream_kind(from, index, &major, &selected) || !selected)
		return S_FALSE;
	video = IsEqualGUID(&major, &MFMediaType_Video);
	/* Without a window there is no video, and words and the like are not shown. */
	if (!from->sinks[index] && ((video && !self->video) || (!video && !IsEqualGUID(&major, &MFMediaType_Audio)))) {
		IMFPresentationDescriptor_DeselectStream(from->streams, index);
		return S_FALSE;
	}
	if (FAILED(status = IMFPresentationDescriptor_GetStreamDescriptorByIndex(from->streams, index, &selected, &stream)))
		return status;
	if (SUCCEEDED(status = add_source(from, stream, to, &last)) && SUCCEEDED(status = add_effects(self, video, to, &last)) &&
		SUCCEEDED(status = sink_of(self, from->sinks[index], video, &sink)) && SUCCEEDED(status = MFCreateTopologyNode(MF_TOPOLOGY_OUTPUT_NODE, &end)) &&
		SUCCEEDED(status = IMFTopologyNode_SetObject(end, sink)) && SUCCEEDED(status = IMFTopology_AddNode(to, end)))
		status = IMFTopologyNode_ConnectOutput(last, 0, end, 0);
	if (sink)
		IUnknown_Release(sink);
	if (end)
		IMFTopologyNode_Release(end);
	if (last)
		IMFTopologyNode_Release(last);
	IMFStreamDescriptor_Release(stream);
	return status;
}

static HRESULT set_topology(player *self, item *next)
{
	IMFTopology *topology;
	BOOL any = FALSE;
	HRESULT status = MFCreateTopology(&topology);
	if (FAILED(status))
		return status;
	for (DWORD index = 0; SUCCEEDED(status) && index < next->count; ++index) {
		status = add_stream(self, next, index, topology);
		any |= status == S_OK;
	}
	if (SUCCEEDED(status))
		status = any ? IMFMediaSession_SetTopology(self->session, MFSESSION_SETTOPOLOGY_IMMEDIATE, topology) : MF_E_TOPO_UNSUPPORTED;
	IMFTopology_Release(topology);
	return status;
}

/* ---- What the session says ---- */

static HRESULT WINAPI listener_query(IMFAsyncCallback *face, REFIID iid, void **out)
{
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IMFAsyncCallback) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMFAsyncCallback_AddRef(face);
	return S_OK;
}
static ULONG WINAPI listener_reference(IMFAsyncCallback *face)
{
	hold_player(FROM_LISTENER(face));
	return 2;
}
static ULONG WINAPI listener_release(IMFAsyncCallback *face)
{
	leave_player(FROM_LISTENER(face));
	return 1;
}
static HRESULT WINAPI listener_parameters(IMFAsyncCallback *face, DWORD *flags, DWORD *queue) { return E_NOTIMPL; }

static void changed(player *self, HRESULT status, MFP_MEDIAPLAYER_STATE state)
{
	static const MFP_EVENT_TYPE types[] = {0, MFP_EVENT_TYPE_PLAY, MFP_EVENT_TYPE_PAUSE, MFP_EVENT_TYPE_STOP, MFP_EVENT_TYPE_POSITION_SET, MFP_EVENT_TYPE_FRAME_STEP};
	news *said = NULL;
	deed what;
	EnterCriticalSection(&self->guard);
	what = answered(self);
	if (self->state != MFP_MEDIAPLAYER_STATE_SHUTDOWN && self->current) {
		/* A start that only moves the place of a paused player leaves it paused. */
		if (SUCCEEDED(status) && (what == DO_PLAY || what == DO_PAUSE || what == DO_STOP))
			self->state = state;
		if (what != DO_NOTHING)
			said = make_news(self, types[what], status, self->current);
	}
	LeaveCriticalSection(&self->guard);
	if (said)
		send_news(self, said);
}

static void topology_ready(player *self, HRESULT status)
{
	news *said;
	item *done, *before = NULL;
	EnterCriticalSection(&self->guard);
	if (!(done = self->coming)) {
		LeaveCriticalSection(&self->guard);
		return;
	}
	self->coming = NULL;
	if (SUCCEEDED(status)) {
		before = self->current;
		self->current = done;
		IMFPMediaItem_AddRef(&done->face);
		if (self->state == MFP_MEDIAPLAYER_STATE_EMPTY)
			self->state = MFP_MEDIAPLAYER_STATE_STOPPED;
		apply_sound(self);
		fit_video(self);
	}
	said = make_news(self, MFP_EVENT_TYPE_MEDIAITEM_SET, status, done);
	LeaveCriticalSection(&self->guard);
	if (said)
		send_news(self, said);
	IMFPMediaItem_Release(&done->face);
	if (before)
		IMFPMediaItem_Release(&before->face);
}

static void let_go(leaving *films)
{
	while (films) {
		leaving *const each = films;
		films = each->next;
		IMFPMediaItem_Release(&each->film->face);
		drop(each);
	}
}

/* The next change of topology takes the film away; called with the guard, before the change is asked for. */
static HRESULT send_off(player *self, item *film)
{
	leaving *const added = film ? grab(sizeof *added) : NULL;
	if (!film)
		return S_OK;
	if (!added)
		return E_OUTOFMEMORY;
	*added = (leaving){self->leaving, film, self->changes + 1};
	self->leaving = added;
	return S_OK;
}

/* A change that is refused leaves what was there before. */
static void topology_changed(player *self, HRESULT status)
{
	leaving *gone = NULL, **at = &self->leaving;
	BOOL last;
	EnterCriticalSection(&self->guard);
	last = ++self->changed == self->changes;
	while (SUCCEEDED(status) && *at) {
		leaving *const each = *at;
		if ((INT)(self->changed - each->until) < 0) {
			at = &each->next;
			continue;
		}
		*at = each->next;
		each->next = gone;
		gone = each;
	}
	LeaveCriticalSection(&self->guard);
	let_go(gone);
	if (FAILED(status) && last)
		topology_ready(self, status);
}

/* Whether the session speaks of what the program asked for last, not of a film that is about to go. */
static BOOL is_settled(player *self)
{
	BOOL settled;
	EnterCriticalSection(&self->guard);
	settled = self->changed == self->changes;
	LeaveCriticalSection(&self->guard);
	return settled;
}

static void ended(player *self)
{
	news *said;
	EnterCriticalSection(&self->guard);
	self->state = MFP_MEDIAPLAYER_STATE_STOPPED;
	self->place = self->current ? self->current->start : 0;
	said = make_news(self, MFP_EVENT_TYPE_PLAYBACK_ENDED, S_OK, self->current);
	LeaveCriticalSection(&self->guard);
	if (said)
		send_news(self, said);
}

static void rate_changed(player *self, HRESULT status, IMFMediaEvent *event)
{
	PROPVARIANT value;
	news *said;
	PropVariantInit(&value);
	IMFMediaEvent_GetValue(event, &value);
	EnterCriticalSection(&self->guard);
	if (SUCCEEDED(status) && value.vt == VT_R4)
		self->rate = value.fltVal;
	if ((said = make_news(self, MFP_EVENT_TYPE_RATE_SET, status, self->current)))
		said->rate.flRate = self->rate;
	LeaveCriticalSection(&self->guard);
	PropVariantClear(&value);
	if (said)
		send_news(self, said);
}

/* Everything else is passed on as it is. */
static void pass_on(player *self, MediaEventType type, HRESULT status, IMFMediaEvent *event)
{
	news *said;
	EnterCriticalSection(&self->guard);
	if ((said = make_news(self, MFP_EVENT_TYPE_MF, status, NULL))) {
		said->session.MFEventType = type;
		said->session.pMFMediaEvent = event;
		IMFMediaEvent_AddRef(event);
		if (self->current) {
			said->session.pMediaItem = &self->current->face;
			IMFPMediaItem_AddRef(&self->current->face);
		}
	}
	LeaveCriticalSection(&self->guard);
	if (said)
		send_news(self, said);
}

static void hear(player *self, IMFMediaEvent *event)
{
	MediaEventType type = MEUnknown;
	HRESULT status = S_OK;
	UINT32 progress;
	IMFMediaEvent_GetType(event, &type);
	IMFMediaEvent_GetStatus(event, &status);
	switch (type) {
	case MESessionTopologySet:
		topology_changed(self, status);
		return;
	case MESessionTopologyStatus:
		if (is_settled(self) && SUCCEEDED(IMFMediaEvent_GetUINT32(event, &MF_EVENT_TOPOLOGY_STATUS, &progress)) && progress == MF_TOPOSTATUS_READY)
			topology_ready(self, status);
		return;
	case MESessionStarted:
		changed(self, status, MFP_MEDIAPLAYER_STATE_PLAYING);
		return;
	case MESessionPaused:
		changed(self, status, MFP_MEDIAPLAYER_STATE_PAUSED);
		return;
	case MESessionStopped:
		changed(self, status, MFP_MEDIAPLAYER_STATE_STOPPED);
		return;
	case MESessionEnded:
		if (is_settled(self))
			ended(self);
		return;
	case MESessionRateChanged:
		rate_changed(self, status, event);
		return;
	case MEError:
		if (is_settled(self))
			tell(self, MFP_EVENT_TYPE_ERROR, FAILED(status) ? status : E_FAIL, NULL);
		return;
	case MESessionTopologiesCleared:
	case MESessionClosed:
	case MESessionNotifyPresentationTime:
	case MEEndOfPresentation:
		return;
	default:
		pass_on(self, type, status, event);
	}
}

static HRESULT WINAPI listener_invoke(IMFAsyncCallback *face, IMFAsyncResult *result)
{
	player *const self = FROM_LISTENER(face);
	IMFMediaSession *session;
	IMFMediaEvent *event;
	EnterCriticalSection(&self->guard);
	if ((session = self->session))
		IMFMediaSession_AddRef(session);
	LeaveCriticalSection(&self->guard);
	if (!session)
		return S_OK;
	if (SUCCEEDED(IMFMediaSession_EndGetEvent(session, result, &event))) {
		hear(self, event);
		IMFMediaEvent_Release(event);
		IMFMediaSession_BeginGetEvent(session, face, NULL);
	}
	IMFMediaSession_Release(session);
	return S_OK;
}

static IMFAsyncCallbackVtbl listener_table = {listener_query, listener_reference, listener_release, listener_parameters, listener_invoke};

/* ---- The methods ---- */

static HRESULT WINAPI player_query(IMFPMediaPlayer *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IMFPMediaPlayer) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMFPMediaPlayer_AddRef(face);
	return S_OK;
}

static ULONG WINAPI player_reference(IMFPMediaPlayer *face) { return InterlockedIncrement(&PLAYER(face)->references); }

static HRESULT WINAPI player_shutdown(IMFPMediaPlayer *face)
{
	player *const self = PLAYER(face);
	IMFMediaSession *session;
	IMFPMediaPlayerCallback *callback;
	item *current, *coming;
	leaving *films;
	EnterCriticalSection(&self->guard);
	session = self->session;
	films = self->leaving;
	self->leaving = NULL;
	callback = self->callback;
	current = self->current;
	coming = self->coming;
	self->session = NULL;
	self->callback = NULL;
	self->current = self->coming = NULL;
	self->waiting = 0;
	self->state = MFP_MEDIAPLAYER_STATE_SHUTDOWN;
	LeaveCriticalSection(&self->guard);
	if (session) {
		IMFMediaSession_Close(session);
		IMFMediaSession_Shutdown(session);
		IMFMediaSession_Release(session);
	}
	if (callback)
		IMFPMediaPlayerCallback_Release(callback);
	if (current)
		IMFPMediaItem_Release(&current->face);
	if (coming)
		IMFPMediaItem_Release(&coming->face);
	let_go(films);
	for (int index = 0; index < EFFECTS; ++index)
		if (self->effects[index].object) {
			IUnknown_Release(self->effects[index].object);
			self->effects[index].object = NULL;
		}
	if (self->messages) {
		MSG left;
		const HWND window = self->messages;
		self->messages = NULL;
		while (PeekMessageW(&left, window, TELL, TELL, PM_REMOVE))
			give(self, (news *)left.lParam);
		DestroyWindow(window);
	}
	if (self->started)
		MFShutdown();
	self->started = FALSE;
	return S_OK;
}

static ULONG WINAPI player_release(IMFPMediaPlayer *face)
{
	player *const self = PLAYER(face);
	const LONG left = InterlockedDecrement(&self->references);
	if (!left) {
		player_shutdown(face);
		leave_player(self);
	}
	return left;
}

/* Every method begins here: what the player cannot do in its state it says at once. */
static HRESULT enter(player *self, BOOL needs_item)
{
	HRESULT status = S_OK;
	EnterCriticalSection(&self->guard);
	if (self->state == MFP_MEDIAPLAYER_STATE_SHUTDOWN)
		status = MF_E_SHUTDOWN;
	else if (needs_item && !self->current && !self->coming)
		status = MF_E_INVALIDREQUEST;
	if (FAILED(status))
		LeaveCriticalSection(&self->guard);
	return status;
}

static HRESULT leave(player *self, HRESULT status)
{
	LeaveCriticalSection(&self->guard);
	return status;
}

static HRESULT WINAPI player_play(IMFPMediaPlayer *face)
{
	player *const self = PLAYER(face);
	const HRESULT status = enter(self, TRUE);
	return FAILED(status) ? status : leave(self, start(self, DO_PLAY));
}

static HRESULT WINAPI player_pause(IMFPMediaPlayer *face)
{
	player *const self = PLAYER(face);
	const HRESULT status = enter(self, TRUE);
	return FAILED(status) ? status : leave(self, halt(self, DO_PAUSE));
}

static HRESULT WINAPI player_stop(IMFPMediaPlayer *face)
{
	player *const self = PLAYER(face);
	const HRESULT status = enter(self, TRUE);
	if (FAILED(status))
		return status;
	self->place = self->current ? self->current->start : 0;
	return leave(self, halt(self, DO_STOP));
}

static LONGLONG now_at(player *self)
{
	IMFClock *clock;
	IMFPresentationClock *time;
	MFTIME moment = 0;
	if (self->place >= 0)
		return self->place;
	if (SUCCEEDED(IMFMediaSession_GetClock(self->session, &clock))) {
		if (SUCCEEDED(IMFClock_QueryInterface(clock, &IID_IMFPresentationClock, (void **)&time))) {
			IMFPresentationClock_GetTime(time, &moment);
			IMFPresentationClock_Release(time);
		}
		IMFClock_Release(clock);
	}
	return moment;
}

static HRESULT move_to(player *self, LONGLONG place, deed what)
{
	HRESULT status;
	self->place = place;
	/* A stopped player starts there when it is told to play. */
	if (self->state == MFP_MEDIAPLAYER_STATE_STOPPED || !self->current) {
		tell(self, what == DO_STEP ? MFP_EVENT_TYPE_FRAME_STEP : MFP_EVENT_TYPE_POSITION_SET, S_OK, self->current);
		return S_OK;
	}
	status = start(self, what);
	if (SUCCEEDED(status) && self->state == MFP_MEDIAPLAYER_STATE_PAUSED)
		status = halt(self, DO_NOTHING);
	return status;
}

static HRESULT WINAPI player_step(IMFPMediaPlayer *face)
{
	player *const self = PLAYER(face);
	HRESULT status = enter(self, TRUE);
	UINT32 rate = 0, scale = 0;
	LONGLONG place;
	if (FAILED(status))
		return status;
	if (!self->current)
		return leave(self, MF_E_INVALIDREQUEST);
	for (DWORD index = 0; index < self->current->count && !rate; ++index) {
		PROPVARIANT value;
		PropVariantInit(&value);
		if (SUCCEEDED(IMFPMediaItem_GetStreamAttribute(&self->current->face, index, &MF_MT_FRAME_RATE, &value)) && value.vt == VT_UI8) {
			rate = value.uhVal.HighPart;
			scale = value.uhVal.LowPart;
		}
		PropVariantClear(&value);
	}
	if (!rate || !scale)
		return leave(self, MF_E_INVALIDREQUEST);
	place = now_at(self) + 10000000LL * scale / rate;
	if (self->state == MFP_MEDIAPLAYER_STATE_PLAYING) {
		halt(self, DO_NOTHING);
		self->state = MFP_MEDIAPLAYER_STATE_PAUSED;
	}
	return leave(self, move_to(self, place, DO_STEP));
}

static HRESULT WINAPI player_set_position(IMFPMediaPlayer *face, REFGUID kind, const PROPVARIANT *value)
{
	player *const self = PLAYER(face);
	HRESULT status;
	UINT64 length;
	if (!kind || !value)
		return E_POINTER;
	if (!IsEqualGUID(kind, &GUID_NULL) || (value->vt != VT_I8 && value->vt != VT_UI8))
		return E_INVALIDARG;
	if (FAILED(status = enter(self, TRUE)))
		return status;
	if (value->hVal.QuadPart < 0 || (self->current && SUCCEEDED(IMFPresentationDescriptor_GetUINT64(self->current->streams, &MF_PD_DURATION, &length)) &&
		value->uhVal.QuadPart > length))
		return leave(self, MF_E_OUT_OF_RANGE);
	return leave(self, move_to(self, value->hVal.QuadPart, DO_SEEK));
}

static HRESULT WINAPI player_position(IMFPMediaPlayer *face, REFGUID kind, PROPVARIANT *out)
{
	player *const self = PLAYER(face);
	HRESULT status;
	if (!kind || !out)
		return E_POINTER;
	PropVariantInit(out);
	if (!IsEqualGUID(kind, &GUID_NULL))
		return E_INVALIDARG;
	if (FAILED(status = enter(self, TRUE)))
		return status;
	out->vt = VT_UI8;
	out->hVal.QuadPart = now_at(self);
	return leave(self, S_OK);
}

static HRESULT WINAPI player_duration(IMFPMediaPlayer *face, REFGUID kind, PROPVARIANT *out)
{
	player *const self = PLAYER(face);
	const HRESULT status = enter(self, TRUE);
	return FAILED(status) ? status : leave(self, IMFPMediaItem_GetDuration(&(self->current ? self->current : self->coming)->face, kind, out));
}

static HRESULT WINAPI player_set_rate(IMFPMediaPlayer *face, float rate)
{
	player *const self = PLAYER(face);
	IMFRateControl *control;
	HRESULT status;
	if (rate == 0)
		return MF_E_OUT_OF_RANGE;
	if (FAILED(status = enter(self, FALSE)))
		return status;
	if (!(control = service(self, &MF_RATE_CONTROL_SERVICE, &IID_IMFRateControl)))
		return leave(self, MF_E_UNSUPPORTED_RATE);
	status = IMFRateControl_SetRate(control, FALSE, rate);
	IMFRateControl_Release(control);
	return leave(self, status);
}

static HRESULT WINAPI player_rate(IMFPMediaPlayer *face, float *out)
{
	player *const self = PLAYER(face);
	const HRESULT status = !out ? E_POINTER : enter(self, FALSE);
	if (FAILED(status))
		return status;
	*out = self->rate;
	return leave(self, S_OK);
}

static HRESULT WINAPI player_rates(IMFPMediaPlayer *face, WINBOOL forward, float *slowest, float *fastest)
{
	player *const self = PLAYER(face);
	const MFRATE_DIRECTION direction = forward ? MFRATE_FORWARD : MFRATE_REVERSE;
	IMFRateSupport *support;
	HRESULT status = enter(self, TRUE);
	if (FAILED(status))
		return status;
	if (!(support = service(self, &MF_RATE_CONTROL_SERVICE, &IID_IMFRateSupport)))
		return leave(self, MF_E_UNSUPPORTED_RATE);
	if (slowest)
		status = IMFRateSupport_GetSlowestRate(support, direction, FALSE, slowest);
	if (SUCCEEDED(status) && fastest)
		status = IMFRateSupport_GetFastestRate(support, direction, FALSE, fastest);
	IMFRateSupport_Release(support);
	return leave(self, status);
}

static HRESULT WINAPI player_state(IMFPMediaPlayer *face, MFP_MEDIAPLAYER_STATE *out)
{
	if (!out)
		return E_POINTER;
	*out = PLAYER(face)->state;
	return S_OK;
}

/* ---- Items ---- */

typedef struct {
	player *owner;
	WCHAR *url;
	IUnknown *object;
	DWORD_PTR user;
} request;

static void created(player *self, HRESULT status, item *made, DWORD_PTR user)
{
	news *const said = make_news(self, MFP_EVENT_TYPE_MEDIAITEM_CREATED, status, made);
	if (!said)
		return;
	said->created.dwUserData = user;
	send_news(self, said);
}

static DWORD WINAPI create_later(void *context)
{
	request *const wanted = context;
	item *made = NULL;
	const HRESULT com = CoInitializeEx(NULL, COINIT_MULTITHREADED), status = make_item(wanted->owner, wanted->url, wanted->object, wanted->user, &made);
	created(wanted->owner, status, made, wanted->user);
	if (made)
		IMFPMediaItem_Release(&made->face);
	if (wanted->object)
		IUnknown_Release(wanted->object);
	leave_player(wanted->owner);
	drop(wanted->url);
	drop(wanted);
	if (SUCCEEDED(com))
		CoUninitialize();
	return 0;
}

static HRESULT create(player *self, const WCHAR *url, IUnknown *object, BOOL now, DWORD_PTR user, IMFPMediaItem **out)
{
	request *wanted;
	item *made;
	HRESULT status;
	if (out)
		*out = NULL;
	if ((!url && !object) || (now && !out))
		return E_POINTER;
	if (!now && (!self->callback || out))
		return MF_E_INVALIDREQUEST;
	if (self->state == MFP_MEDIAPLAYER_STATE_SHUTDOWN)
		return MF_E_SHUTDOWN;
	if (now) {
		if (SUCCEEDED(status = make_item(self, url, object, user, &made)))
			*out = &made->face;
		return status;
	}
	if (!(wanted = grab(sizeof *wanted)) || (url && !(wanted->url = grab((lstrlenW(url) + 1) * sizeof *url)))) {
		drop(wanted);
		return E_OUTOFMEMORY;
	}
	if (url)
		lstrcpyW(wanted->url, url);
	if ((wanted->object = object))
		IUnknown_AddRef(object);
	wanted->user = user;
	hold_player(wanted->owner = self);
	if (QueueUserWorkItem(create_later, wanted, WT_EXECUTELONGFUNCTION))
		return S_OK;
	create_later(wanted);
	return S_OK;
}

static HRESULT WINAPI player_item_of_url(IMFPMediaPlayer *face, LPCWSTR url, WINBOOL now, DWORD_PTR user, IMFPMediaItem **out)
{
	return create(PLAYER(face), url, NULL, now, user, out);
}

static HRESULT WINAPI player_item_of_object(IMFPMediaPlayer *face, IUnknown *object, WINBOOL now, DWORD_PTR user, IMFPMediaItem **out)
{
	return create(PLAYER(face), NULL, object, now, user, out);
}

static HRESULT WINAPI player_set_item(IMFPMediaPlayer *face, IMFPMediaItem *next)
{
	player *const self = PLAYER(face);
	item *const wanted = own_item(next), *before;
	HRESULT status;
	if (!next)
		return E_POINTER;
	if (!wanted || wanted->owner != self)
		return E_INVALIDARG;
	if (FAILED(status = enter(self, FALSE)))
		return status;
	before = self->coming;
	if (FAILED(status = send_off(self, before)))
		return leave(self, status);
	IMFPMediaItem_AddRef(next);
	self->coming = wanted;
	/* What played stops, and the new item is played from its start. */
	if (self->state == MFP_MEDIAPLAYER_STATE_PLAYING || self->state == MFP_MEDIAPLAYER_STATE_PAUSED) {
		halt(self, DO_STOP);
		self->state = MFP_MEDIAPLAYER_STATE_STOPPED;
	}
	self->place = wanted->start;
	if (FAILED(status = set_topology(self, wanted))) {
		/* The film asked for before is still the one to come. */
		self->coming = before;
		if (before) {
			leaving *const kept = self->leaving;
			self->leaving = kept->next;
			drop(kept);
		}
		IMFPMediaItem_Release(next);
	} else
		++self->changes;
	return leave(self, status);
}

static HRESULT WINAPI player_clear_item(IMFPMediaPlayer *face)
{
	player *const self = PLAYER(face);
	item *before;
	HRESULT status = enter(self, FALSE);
	if (FAILED(status))
		return status;
	before = self->current;
	if (FAILED(status = send_off(self, before)))
		return leave(self, status);
	if (before)
		IMFPMediaItem_AddRef(&before->face);
	self->current = NULL;
	if (self->coming && SUCCEEDED(send_off(self, self->coming)))
		self->coming = NULL;
	/* The session stops and lets go of what it plays. */
	if (SUCCEEDED(status = IMFMediaSession_SetTopology(self->session, MFSESSION_SETTOPOLOGY_CLEAR_CURRENT, NULL)))
		++self->changes;
	self->state = MFP_MEDIAPLAYER_STATE_EMPTY;
	tell(self, MFP_EVENT_TYPE_MEDIAITEM_CLEARED, status, before);
	leave(self, S_OK);
	if (before)
		IMFPMediaItem_Release(&before->face);
	return status;
}

static HRESULT WINAPI player_item(IMFPMediaPlayer *face, IMFPMediaItem **out)
{
	player *const self = PLAYER(face);
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (FAILED(status = enter(self, FALSE)))
		return status;
	if (!self->current)
		return leave(self, MF_E_NOT_FOUND);
	*out = &self->current->face;
	IMFPMediaItem_AddRef(*out);
	return leave(self, S_OK);
}

/* ---- Sound ---- */

#define ANSWER(field) \
	player *const self = PLAYER(face); \
	const HRESULT status = !out ? E_POINTER : enter(self, FALSE); \
	if (FAILED(status)) \
		return status; \
	*out = self->field; \
	return leave(self, S_OK)

#define KEEP(field, value, apply) \
	player *const self = PLAYER(face); \
	const HRESULT status = enter(self, FALSE); \
	if (FAILED(status)) \
		return status; \
	self->field = value; \
	apply(self); \
	return leave(self, S_OK)

static HRESULT WINAPI player_volume(IMFPMediaPlayer *face, float *out) { ANSWER(volume); }
static HRESULT WINAPI player_set_volume(IMFPMediaPlayer *face, float volume)
{
	if (volume < 0 || volume > 1)
		return MF_E_OUT_OF_RANGE;
	KEEP(volume, volume, apply_sound);
}
static HRESULT WINAPI player_balance(IMFPMediaPlayer *face, float *out) { ANSWER(balance); }
static HRESULT WINAPI player_set_balance(IMFPMediaPlayer *face, float balance)
{
	if (balance < -1 || balance > 1)
		return MF_E_OUT_OF_RANGE;
	KEEP(balance, balance, apply_sound);
}
static HRESULT WINAPI player_mute(IMFPMediaPlayer *face, WINBOOL *out) { ANSWER(mute); }
static HRESULT WINAPI player_set_mute(IMFPMediaPlayer *face, WINBOOL mute) { KEEP(mute, mute, apply_sound); }

/* ---- Video ---- */

static HRESULT sizes(player *self, BOOL ideal, SIZE *first, SIZE *second)
{
	IMFVideoDisplayControl *control;
	HRESULT status = enter(self, TRUE);
	if (FAILED(status))
		return status;
	if (!(control = display(self)))
		return leave(self, MF_E_INVALIDREQUEST);
	status = ideal ? IMFVideoDisplayControl_GetIdealVideoSize(control, first, second) : IMFVideoDisplayControl_GetNativeVideoSize(control, first, second);
	IMFVideoDisplayControl_Release(control);
	return leave(self, status);
}

static HRESULT WINAPI player_native_size(IMFPMediaPlayer *face, SIZE *video, SIZE *aspect) { return sizes(PLAYER(face), FALSE, video, aspect); }
static HRESULT WINAPI player_ideal_size(IMFPMediaPlayer *face, SIZE *least, SIZE *most) { return sizes(PLAYER(face), TRUE, least, most); }
static HRESULT WINAPI player_set_part(IMFPMediaPlayer *face, const MFVideoNormalizedRect *part)
{
	if (!part)
		return E_POINTER;
	if (part->left < 0 || part->top < 0 || part->right > 1 || part->bottom > 1 || part->left > part->right || part->top > part->bottom)
		return E_INVALIDARG;
	KEEP(part, *part, fit_video);
}
static HRESULT WINAPI player_part(IMFPMediaPlayer *face, MFVideoNormalizedRect *out) { ANSWER(part); }
static HRESULT WINAPI player_set_aspect(IMFPMediaPlayer *face, DWORD mode)
{
	if (mode & ~(DWORD)MFVideoARMode_Mask)
		return E_INVALIDARG;
	KEEP(aspect, mode, fit_video);
}
static HRESULT WINAPI player_aspect(IMFPMediaPlayer *face, DWORD *out) { ANSWER(aspect); }
static HRESULT WINAPI player_window(IMFPMediaPlayer *face, HWND *out) { ANSWER(video); }

static HRESULT WINAPI player_update(IMFPMediaPlayer *face)
{
	player *const self = PLAYER(face);
	IMFVideoDisplayControl *control;
	HRESULT status = enter(self, FALSE);
	if (FAILED(status))
		return status;
	if (FAILED(status = fit_video(self)) || !(control = display(self)))
		return leave(self, status);
	status = IMFVideoDisplayControl_RepaintVideo(control);
	IMFVideoDisplayControl_Release(control);
	return leave(self, status);
}

static HRESULT WINAPI player_set_border(IMFPMediaPlayer *face, COLORREF color) { KEEP(border, color, fit_video); }
static HRESULT WINAPI player_border(IMFPMediaPlayer *face, COLORREF *out) { ANSWER(border); }

/* ---- Effects, which count from the next item on ---- */

static HRESULT WINAPI player_insert_effect(IMFPMediaPlayer *face, IUnknown *object, WINBOOL optional)
{
	player *const self = PLAYER(face);
	HRESULT status = !object ? E_POINTER : enter(self, FALSE);
	int index = 0;
	if (FAILED(status))
		return status;
	while (index < EFFECTS && self->effects[index].object && self->effects[index].object != object)
		++index;
	if (index == EFFECTS || self->effects[index].object)
		return leave(self, index == EFFECTS ? E_OUTOFMEMORY : MF_E_INVALIDINDEX);
	self->effects[index].object = object;
	IUnknown_AddRef(object);
	self->effects[index].optional = optional;
	return leave(self, S_OK);
}

static HRESULT WINAPI player_remove_effect(IMFPMediaPlayer *face, IUnknown *object)
{
	player *const self = PLAYER(face);
	const HRESULT status = !object ? E_POINTER : enter(self, FALSE);
	if (FAILED(status))
		return status;
	for (int index = 0; index < EFFECTS; ++index)
		if (self->effects[index].object == object) {
			IUnknown_Release(object);
			MoveMemory(self->effects + index, self->effects + index + 1, (EFFECTS - index - 1) * sizeof *self->effects);
			self->effects[EFFECTS - 1].object = NULL;
			return leave(self, S_OK);
		}
	return leave(self, MF_E_NOT_FOUND);
}

static HRESULT WINAPI player_remove_effects(IMFPMediaPlayer *face)
{
	player *const self = PLAYER(face);
	const HRESULT status = enter(self, FALSE);
	if (FAILED(status))
		return status;
	for (int index = 0; index < EFFECTS && self->effects[index].object; ++index) {
		IUnknown_Release(self->effects[index].object);
		self->effects[index].object = NULL;
	}
	return leave(self, S_OK);
}

static IMFPMediaPlayerVtbl player_table = {player_query, player_reference, player_release, player_play, player_pause, player_stop, player_step,
	player_set_position, player_position, player_duration, player_set_rate, player_rate, player_rates, player_state, player_item_of_url,
	player_item_of_object, player_set_item, player_clear_item, player_item, player_volume, player_set_volume, player_balance, player_set_balance,
	player_mute, player_set_mute, player_native_size, player_ideal_size, player_set_part, player_part, player_set_aspect, player_aspect, player_window,
	player_update, player_set_border, player_border, player_insert_effect, player_remove_effect, player_remove_effects, player_shutdown};

/* ---- A new one ---- */

static HRESULT open_session(player *self)
{
	const WNDCLASSW class = {0, window_message, 0, 0, module, NULL, NULL, NULL, NULL, window_class};
	HRESULT status = MFStartup(MF_VERSION, MFSTARTUP_FULL);
	if (FAILED(status))
		return status;
	self->started = TRUE;
	if (!self->free_threaded) {
		RegisterClassW(&class);
		if (!(self->messages = CreateWindowExW(0, window_class, NULL, 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, module, NULL)))
			return HRESULT_FROM_WIN32(GetLastError());
	}
	if (FAILED(status = MFCreateMediaSession(NULL, &self->session)))
		return status;
	return IMFMediaSession_BeginGetEvent(self->session, &self->listener, NULL);
}

EXPORT HRESULT WINAPI MFPCreateMediaPlayer(LPCWSTR url, WINBOOL play, MFP_CREATION_OPTIONS options, IMFPMediaPlayerCallback *callback, HWND window,
	IMFPMediaPlayer **out)
{
	player *self;
	IMFPMediaItem *first;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!(self = grab(sizeof *self)))
		return E_OUTOFMEMORY;
	self->face.lpVtbl = &player_table;
	self->listener.lpVtbl = &listener_table;
	self->references = self->uses = 1;
	InitializeCriticalSection(&self->guard);
	if ((self->callback = callback))
		IMFPMediaPlayerCallback_AddRef(callback);
	self->free_threaded = (options & MFP_OPTION_FREE_THREADED_CALLBACK) != 0;
	self->video = window;
	self->volume = self->rate = self->part.right = self->part.bottom = 1;
	self->aspect = MFVideoARMode_PreservePicture;
	status = open_session(self);
	if (SUCCEEDED(status) && url && SUCCEEDED(status = create(self, url, NULL, TRUE, 0, &first))) {
		created(self, S_OK, own_item(first), 0);
		status = player_set_item(&self->face, first);
		IMFPMediaItem_Release(first);
		if (SUCCEEDED(status) && play)
			status = player_play(&self->face);
	}
	if (FAILED(status)) {
		player_release(&self->face);
		return status;
	}
	*out = &self->face;
	return S_OK;
}

/* The same through an object that says how, of which nothing here depends. */
EXPORT HRESULT WINAPI MFPCreateMediaPlayerEx(LPCWSTR url, WINBOOL play, MFP_CREATION_OPTIONS options, IMFPMediaPlayerCallback *callback, HWND window,
	IUnknown *configuration, IMFPMediaPlayer **out)
{
	return MFPCreateMediaPlayer(url, play, options, callback, window, out);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		module = instance;
	return TRUE;
}
