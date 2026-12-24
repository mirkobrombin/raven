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
