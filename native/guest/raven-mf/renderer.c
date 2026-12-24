/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mf component: the audio renderer. It is also a time source, whose time is that of the sound heard. */
#include "sink.h"
#include "sound.h"

typedef struct {
	IMFPresentationTimeSource source;
	IMFSimpleAudioVolume volume;
	IMFAudioStreamVolume levels;
	single_sink *sink;
	sound *sound;
} renderer;

#define FACE(iface, member, query) FACE_OF(renderer, iface, member, query)

static ULONG reference(renderer *self) { return reference_sink(self->sink); }
static ULONG release(renderer *self) { return release_sink(self->sink); }

static HRESULT give(renderer *self, void *found, void **out)
{
	if (!out)
		return E_POINTER;
	if (!(*out = found))
		return E_NOINTERFACE;
	reference(self);
	return S_OK;
}

static HRESULT query_source(renderer *self, REFIID iid, void **out)
{
	return same(iid, &IID_IMFPresentationTimeSource) || same(iid, &IID_IMFClock) ? give(self, &self->source, out) :
		IMFMediaSink_QueryInterface(face_of_sink(self->sink), iid, out);
}

static HRESULT query_volume(renderer *self, REFIID iid, void **out)
{
	return give(self, same(iid, &IID_IUnknown) || same(iid, &IID_IMFSimpleAudioVolume) ? &self->volume : NULL, out);
}

static HRESULT query_levels(renderer *self, REFIID iid, void **out)
{
	return give(self, same(iid, &IID_IUnknown) || same(iid, &IID_IMFAudioStreamVolume) ? &self->levels : NULL, out);
}

/* ---- telling the time ---- */

FACE(IMFPresentationTimeSource, source, query_source)

static HRESULT WINAPI source_characteristics(IMFPresentationTimeSource *self, DWORD *out)
{
	if (!out)
		return E_POINTER;
	*out = MFCLOCK_CHARACTERISTICS_FLAG_FREQUENCY_10MHZ;
	return S_OK;
}

static HRESULT WINAPI source_correlated(IMFPresentationTimeSource *self, DWORD reserved, LONGLONG *time, MFTIME *moment)
{
	if (!time || !moment)
		return E_POINTER;
	*time = sound_time(of_source(self)->sound);
	*moment = MFGetSystemTime();
	return S_OK;
}

static HRESULT WINAPI source_continuity(IMFPresentationTimeSource *self, DWORD *out)
{
	if (!out)
		return E_POINTER;
	*out = 0;
	return S_OK;
}

static HRESULT WINAPI source_state(IMFPresentationTimeSource *self, DWORD reserved, MFCLOCK_STATE *out)
{
	if (!out)
		return E_POINTER;
	*out = sound_state(of_source(self)->sound);
	return S_OK;
}

static HRESULT WINAPI source_properties(IMFPresentationTimeSource *self, MFCLOCK_PROPERTIES *out)
{
	if (!out)
		return E_POINTER;
	memset(out, 0, sizeof *out);
	out->qwClockFrequency = MFCLOCK_FREQUENCY_HNS;
	out->dwClockTolerance = MFCLOCK_TOLERANCE_UNKNOWN;
	out->dwClockJitter = MFCLOCK_JITTER_DPC;
	return S_OK;
}

static HRESULT WINAPI source_underlying(IMFPresentationTimeSource *self, IMFClock **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return MF_E_NO_CLOCK;
}

static IMFPresentationTimeSourceVtbl source_table = {
	source_query, source_reference, source_release, source_characteristics, source_correlated, source_continuity, source_state, source_properties, source_underlying
};

/* ---- its volume ---- */

FACE(IMFSimpleAudioVolume, volume, query_volume)
static ISimpleAudioVolume *volume_of(IMFSimpleAudioVolume *self) { return sound_volume(of_volume(self)->sound); }
static HRESULT WINAPI volume_set(IMFSimpleAudioVolume *self, float level) { return ISimpleAudioVolume_SetMasterVolume(volume_of(self), level, NULL); }
static HRESULT WINAPI volume_get(IMFSimpleAudioVolume *self, float *out) { return ISimpleAudioVolume_GetMasterVolume(volume_of(self), out); }
static HRESULT WINAPI volume_set_mute(IMFSimpleAudioVolume *self, WINBOOL mute) { return ISimpleAudioVolume_SetMute(volume_of(self), mute, NULL); }
static HRESULT WINAPI volume_get_mute(IMFSimpleAudioVolume *self, WINBOOL *out) { return ISimpleAudioVolume_GetMute(volume_of(self), out); }
static IMFSimpleAudioVolumeVtbl volume_table = {volume_query, volume_reference, volume_release, volume_set, volume_get, volume_set_mute, volume_get_mute};

FACE(IMFAudioStreamVolume, levels, query_levels)
/* Passes a call on to the volume of the endpoint's stream. */
#define LEVELS(name, parameters, method, ...) \
static HRESULT WINAPI levels_##name parameters \
{ \
	IAudioStreamVolume *levels; \
	HRESULT status = sound_levels(of_levels(self)->sound, &levels); \
	if (SUCCEEDED(status)) { \
		status = IAudioStreamVolume_##method(levels, __VA_ARGS__); \
		IAudioStreamVolume_Release(levels); \
	} \
	return status; \
}
LEVELS(count, (IMFAudioStreamVolume *self, UINT32 *out), GetChannelCount, out)
LEVELS(set, (IMFAudioStreamVolume *self, UINT32 channel, const float level), SetChannelVolume, channel, level)
LEVELS(get, (IMFAudioStreamVolume *self, UINT32 channel, float *out), GetChannelVolume, channel, out)
LEVELS(set_all, (IMFAudioStreamVolume *self, UINT32 count, const float *levels_given), SetAllVolumes, count, levels_given)
LEVELS(get_all, (IMFAudioStreamVolume *self, UINT32 count, float *out), GetAllVolumes, count, out)
static IMFAudioStreamVolumeVtbl levels_table = {
	levels_query, levels_reference, levels_release, levels_count, levels_set, levels_get, levels_set_all, levels_get_all
};

/* ---- what the sink does ---- */

static HRESULT find_interface(void *owner, REFIID iid, void **out)
{
	renderer *const self = owner;
	return give(self, same(iid, &IID_IMFPresentationTimeSource) || same(iid, &IID_IMFClock) ? &self->source : NULL, out);
}

static HRESULT find_service(void *owner, REFGUID service, REFIID iid, void **out)
{
	if (same(service, &MR_POLICY_VOLUME_SERVICE))
		return query_volume(owner, iid, out);
	return same(service, &MR_STREAM_VOLUME_SERVICE) ? query_levels(owner, iid, out) : MF_E_UNSUPPORTED_SERVICE;
}

static HRESULT major(void *owner, GUID *out)
{
	*out = MFMediaType_Audio;
	return S_OK;
}

static HRESULT type_at(void *owner, DWORD index, IMFMediaType **out) { return sound_type(((renderer *)owner)->sound, index, out); }
static HRESULT supports(void *owner, IMFMediaType *type) { return sound_plays(((renderer *)owner)->sound, type); }
static HRESULT set_type(void *owner, IMFMediaType *type) { return set_sound_type(((renderer *)owner)->sound, type); }
static HRESULT add(void *owner, IMFSample *sample) { return add_sound(((renderer *)owner)->sound, sample); }
static HRESULT mark(void *owner, BOOL ends, const PROPVARIANT *context) { return mark_sound(((renderer *)owner)->sound, ends, context); }
static HRESULT flush(void *owner) { return flush_sound(((renderer *)owner)->sound); }
static HRESULT preroll(void *owner) { return preroll_sound(((renderer *)owner)->sound); }
static void set_clock(void *owner, IMFPresentationClock *clock) { set_sound_clock(((renderer *)owner)->sound, clock); }
static HRESULT start(void *owner, MFTIME moment, LONGLONG offset) { return start_sound(((renderer *)owner)->sound, offset); }
static HRESULT stop(void *owner, MFTIME moment) { return stop_sound(((renderer *)owner)->sound); }
static HRESULT pause_playing(void *owner, MFTIME moment) { return pause_sound(((renderer *)owner)->sound); }
static HRESULT restart(void *owner, MFTIME moment) { return restart_sound(((renderer *)owner)->sound); }
static HRESULT set_rate(void *owner, MFTIME moment, float rate) { return rate == 1.0f ? S_OK : MF_E_UNSUPPORTED_RATE; }
static void end(void *owner) { end_sound(((renderer *)owner)->sound); }

static void free_renderer(void *owner)
{
	free_sound(((renderer *)owner)->sound);
	LocalFree(owner);
}

static const sink_operations operations = {
	.query = find_interface, .service = find_service, .major = major, .type_count = 2, .type = type_at, .supports = supports, .set_type = set_type,
	.add = add, .mark = mark, .flush = flush, .preroll = preroll, .set_clock = set_clock, .start = start, .stop = stop, .pause = pause_playing,
	.restart = restart, .rate = set_rate, .end = end, .free = free_renderer
};

/* ---- making one ---- */

EXPORT HRESULT WINAPI MFCreateAudioRenderer(IMFAttributes *wanted, IMFMediaSink **out)
{
	renderer *self;
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!(self = LocalAlloc(LPTR, sizeof *self)))
		return E_OUTOFMEMORY;
	self->source.lpVtbl = &source_table;
	self->volume.lpVtbl = &volume_table;
	self->levels.lpVtbl = &levels_table;
	if (SUCCEEDED(status = make_sink(&operations, MEDIASINK_FIXED_STREAMS | MEDIASINK_CAN_PREROLL, &self->sink)) &&
		FAILED(status = open_sound(wanted, events_of_sink(self->sink), &self->sound)))
		release(self);
	if (FAILED(status)) {
		LocalFree(self);
		return status;
	}
	own_sink(self->sink, self);
	*out = face_of_sink(self->sink);
	return S_OK;
}

static HRESULT make_renderer(IMFAttributes *wanted, IUnknown *with, IUnknown **out) { return MFCreateAudioRenderer(wanted, (IMFMediaSink **)out); }
static void shut_renderer(IUnknown *sink) { IMFMediaSink_Shutdown((IMFMediaSink *)sink); }

EXPORT HRESULT WINAPI MFCreateAudioRendererActivate(IMFActivate **out)
{
	static const maker renderers = {make_renderer, shut_renderer};
	if (!out)
		return E_POINTER;
	*out = NULL;
	return make_activate(NULL, &renderers, NULL, out);
}
