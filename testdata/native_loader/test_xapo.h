// An XAPO of a test client that links no C library: by its flags and channels a gain run in place with its parameters, a downmix of two
// channels to one, or a probe of the last sample and the frames that reach it; it counts references, unlocks and passes run disabled.
#pragma once

#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmreg.h>
#include <xapo.h>
static const GUID iid_unknown = {0x00000000, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID iid_xapo = {0xa410b984, 0x9839, 0x4819, {0xa0, 0xbe, 0x28, 0x56, 0xae, 0x6b, 0x3a, 0xdb}};
static const GUID iid_parameters = {0x26d95c66, 0x80f2, 0x499a, {0xad, 0x54, 0x5a, 0xe7, 0xf0, 0x1c, 0x6d, 0x98}};

typedef struct effect {
	IXAPO IXAPO_iface;
	IXAPOParameters IXAPOParameters_iface;
	LONG refs;
	UINT32 flags, locked_in, locked_out, locked_rate, unlocks, disabled_passes;
	float gain;
	volatile LONG frames;
	volatile float seen;
} effect;
static BOOL same(const GUID *a, const GUID *b)
{
	for (int index = 0; index < 16; ++index)
		if (((const BYTE *)a)[index] != ((const BYTE *)b)[index])
			return FALSE;
	return TRUE;
}

static effect *from_xapo(IXAPO *iface) { return CONTAINING_RECORD(iface, effect, IXAPO_iface); }
static effect *from_parameters(IXAPOParameters *iface) { return CONTAINING_RECORD(iface, effect, IXAPOParameters_iface); }
static HRESULT WINAPI query(IXAPO *iface, REFIID iid, void **out)
{
	effect *self = from_xapo(iface);
	*out = same(iid, &iid_unknown) || same(iid, &iid_xapo) ? (void *)&self->IXAPO_iface :
		same(iid, &iid_parameters) && self->flags & XAPO_FLAG_INPLACE_SUPPORTED ? (void *)&self->IXAPOParameters_iface : NULL;
	if (*out)
		InterlockedIncrement(&self->refs);
	return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI add_ref(IXAPO *iface) { return InterlockedIncrement(&from_xapo(iface)->refs); }
static ULONG WINAPI release(IXAPO *iface) { return InterlockedDecrement(&from_xapo(iface)->refs); }
static HRESULT WINAPI registration(IXAPO *iface, XAPO_REGISTRATION_PROPERTIES **out)
{
	if (!(*out = CoTaskMemAlloc(sizeof **out)))
		return E_OUTOFMEMORY;
	**out = (XAPO_REGISTRATION_PROPERTIES){.Flags = from_xapo(iface)->flags, .MinInputBufferCount = 1, .MaxInputBufferCount = 1,
		.MinOutputBufferCount = 1, .MaxOutputBufferCount = 1};
	return S_OK;
}
static HRESULT WINAPI supported(IXAPO *iface, const WAVEFORMATEX *other, const WAVEFORMATEX *format, WAVEFORMATEX **nearest) { return S_OK; }
static HRESULT WINAPI initialize(IXAPO *iface, const void *data, UINT32 size) { return S_OK; }
static void WINAPI reset(IXAPO *iface) {}
static HRESULT WINAPI lock(IXAPO *iface, UINT32 inputs, const XAPO_LOCKFORPROCESS_BUFFER_PARAMETERS *in, UINT32 outputs,
	const XAPO_LOCKFORPROCESS_BUFFER_PARAMETERS *out)
{
	effect *self = from_xapo(iface);
	self->locked_in = in->pFormat->nChannels, self->locked_out = out->pFormat->nChannels, self->locked_rate = in->pFormat->nSamplesPerSec;
	return inputs == 1 && outputs == 1 && in->pFormat->wFormatTag == WAVE_FORMAT_IEEE_FLOAT && in->pFormat->wBitsPerSample == 32 &&
		out->pFormat->nSamplesPerSec == self->locked_rate ? S_OK : E_INVALIDARG;
}

static void WINAPI unlock(IXAPO *iface) { ++from_xapo(iface)->unlocks; }
static void WINAPI process(IXAPO *iface, UINT32 inputs, const XAPO_PROCESS_BUFFER_PARAMETERS *in, UINT32 outputs,
	XAPO_PROCESS_BUFFER_PARAMETERS *out, BOOL enabled)
{
	effect *self = from_xapo(iface);
	const float *from = in->pBuffer;
	float *into = out->pBuffer;
	const UINT32 frames = in->ValidFrameCount, channels = self->locked_in;
	self->disabled_passes += !enabled;
	if (channels == 2 && self->locked_out == 1)
		for (UINT32 index = 0; index < frames; ++index)
			into[index] = (from[index * 2] + from[index * 2 + 1]) / 2;
	else if (self->flags & XAPO_FLAG_INPLACE_SUPPORTED) {
		if (from != into)
			return;
		for (UINT32 index = 0; index < frames * channels; ++index)
			into[index] *= enabled ? self->gain : 1;
	} else if (frames && in->BufferFlags == XAPO_BUFFER_VALID) {
		self->seen = from[frames - 1];
		InterlockedExchangeAdd(&self->frames, frames);
		for (UINT32 index = 0; index < frames * channels; ++index)
			into[index] = from[index];
	}
	out->BufferFlags = in->BufferFlags;
	out->ValidFrameCount = frames;
}
static UINT32 WINAPI same_frames(IXAPO *iface, UINT32 frames) { return frames; }
static HRESULT WINAPI parameters_query(IXAPOParameters *iface, REFIID iid, void **out) { return query(&from_parameters(iface)->IXAPO_iface, iid, out); }
static ULONG WINAPI parameters_add_ref(IXAPOParameters *iface) { return add_ref(&from_parameters(iface)->IXAPO_iface); }
static ULONG WINAPI parameters_release(IXAPOParameters *iface) { return release(&from_parameters(iface)->IXAPO_iface); }
static void WINAPI set_parameters(IXAPOParameters *iface, const void *data, UINT32 size) { if (size == 4) from_parameters(iface)->gain = *(const float *)data; }
static void WINAPI get_parameters(IXAPOParameters *iface, void *data, UINT32 size) { if (size == 4) *(float *)data = from_parameters(iface)->gain; }

static IXAPOVtbl xapo_table = {query, add_ref, release, registration, supported, supported, initialize, reset, lock, unlock, process,
	same_frames, same_frames};
static IXAPOParametersVtbl parameters_table = {parameters_query, parameters_add_ref, parameters_release, set_parameters, get_parameters};
