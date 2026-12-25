/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven MP3 object component: mp3dmod.dll, the media object that reads MPEG layer 3 for programs and engines that decode sound themselves.
 *
 * It keeps the buffer it is given until all of its frames went out, and leaves out the silence that the format begins every sound with. */
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <cguid.h>
#include <mmreg.h>
#include <mediaobj.h>
#include <mediaerr.h>
#include <dmort.h>
#include <uuids.h>
#include <string.h>
#include "../raven-acm/layer3.h"

DEFINE_GUID(layer3_object, 0xbbeea841, 0x0a63, 0x4f52, 0xa7, 0xab, 0xa9, 0xb3, 0xa8, 0x4e, 0xd3, 0x8a);

/* The sounds the filters of the format are late by. */
enum { LATE = 528 };

typedef struct {
	IMediaObject face;
	LONG references;
	CRITICAL_SECTION lock;
	DMO_MEDIA_TYPE types[2];
	BOOL set[2];
	WAVEFORMATEX in, out;
	layer3 reader;
	SHORT sounds[LAYER3_MOST];
	IMediaBuffer *given;
	DWORD read;
	/* The part of a frame that a buffer ended with. */
	BYTE *held;
	DWORD held_size, held_room;
	/* The sounds still to be left out, those that went out since `since`, and the time of that. */
	DWORD late;
	ULONGLONG gone;
	REFERENCE_TIME since;
} object;

static volatile LONG objects;

static object *object_of(IMediaObject *self) { return CONTAINING_RECORD(self, object, face); }

static HRESULT WINAPI object_query(IMediaObject *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IMediaObject) ? self : NULL;
	return *out ? InterlockedIncrement(&object_of(self)->references), S_OK : E_NOINTERFACE;
}
static ULONG WINAPI object_reference(IMediaObject *self) { return InterlockedIncrement(&object_of(self)->references); }

static void drop_buffer(object *self)
{
	if (self->given)
		IMediaBuffer_Release(self->given);
	self->given = NULL;
	self->read = 0;
}

static void restart(object *self)
{
	drop_buffer(self);
	memset(&self->reader, 0, sizeof self->reader);
	self->held_size = 0;
	self->late = LATE;
	self->gone = 0;
	self->since = 0;
}

static ULONG WINAPI object_release(IMediaObject *self)
{
	object *const gone = object_of(self);
	const ULONG left = InterlockedDecrement(&gone->references);
	if (!left) {
		drop_buffer(gone);
		for (int side = 0; side < 2; ++side)
			if (gone->set[side])
				MoFreeMediaType(&gone->types[side]);
		if (gone->held)
			HeapFree(GetProcessHeap(), 0, gone->held);
		DeleteCriticalSection(&gone->lock);
		HeapFree(GetProcessHeap(), 0, gone);
		InterlockedDecrement(&objects);
	}
	return left;
}

/* ---- the streams and their types ---- */

static HRESULT WINAPI object_streams(IMediaObject *self, DWORD *ins, DWORD *outs)
{
	(void)self;
	if (!ins || !outs)
		return E_POINTER;
	*ins = *outs = 1;
	return S_OK;
}
static HRESULT WINAPI object_stream_about(IMediaObject *self, DWORD stream, DWORD *flags)
{
	(void)self;
	return stream ? DMO_E_INVALIDSTREAMINDEX : flags ? (*flags = 0, S_OK) : E_POINTER;
}

static GUID subtype_of(DWORD tag)
{
	GUID made = MEDIASUBTYPE_PCM;
	made.Data1 = tag;
	return made;
}

static HRESULT WINAPI object_input_type(IMediaObject *self, DWORD stream, DWORD index, DMO_MEDIA_TYPE *out)
{
	(void)self;
	if (stream)
		return DMO_E_INVALIDSTREAMINDEX;
	if (index)
		return DMO_E_NO_MORE_ITEMS;
	if (out)
		*out = (DMO_MEDIA_TYPE){.majortype = MEDIATYPE_Audio, .subtype = subtype_of(WAVE_FORMAT_MPEGLAYER3)};
	return S_OK;
}

/* Both channels before one, and whole sounds before short ones. */
static HRESULT WINAPI object_output_type(IMediaObject *self, DWORD stream, DWORD index, DMO_MEDIA_TYPE *out)
{
	object *const mine = object_of(self);
	if (stream)
		return DMO_E_INVALIDSTREAMINDEX;
	if (!mine->set[0])
		return DMO_E_TYPE_NOT_SET;
	if (index >= 2u * mine->in.nChannels)
		return DMO_E_NO_MORE_ITEMS;
	if (!out)
		return S_OK;
	const HRESULT status = MoInitMediaType(out, sizeof(WAVEFORMATEXTENSIBLE));
	if (FAILED(status))
		return status;
	WAVEFORMATEX *const wave = (WAVEFORMATEX *)out->pbFormat;
	memset(wave, 0, sizeof(WAVEFORMATEXTENSIBLE));
	wave->wFormatTag = WAVE_FORMAT_PCM;
	wave->nChannels = (WORD)(mine->in.nChannels - index / 2);
	wave->nSamplesPerSec = mine->in.nSamplesPerSec;
	wave->wBitsPerSample = index % 2 ? 8 : 16;
	wave->nBlockAlign = (WORD)(wave->nChannels * wave->wBitsPerSample / 8);
	wave->nAvgBytesPerSec = wave->nSamplesPerSec * wave->nBlockAlign;
	out->majortype = MEDIATYPE_Audio;
	out->subtype = MEDIASUBTYPE_PCM;
	out->bFixedSizeSamples = out->bTemporalCompression = FALSE;
	out->lSampleSize = 0;
	out->formattype = FORMAT_WaveFormatEx;
	out->pUnk = NULL;
	return S_OK;
}

static BOOL has_wave(const DMO_MEDIA_TYPE *type)
{
	return IsEqualGUID(&type->majortype, &MEDIATYPE_Audio) && IsEqualGUID(&type->formattype, &FORMAT_WaveFormatEx) && type->cbFormat >= sizeof(WAVEFORMATEX) && type->pbFormat;
}
static BOOL takes(const DMO_MEDIA_TYPE *type)
{
	const GUID wanted = subtype_of(WAVE_FORMAT_MPEGLAYER3);
	const WAVEFORMATEX *const wave = (const WAVEFORMATEX *)type->pbFormat;
	return has_wave(type) && IsEqualGUID(&type->subtype, &wanted) && wave->nSamplesPerSec && (wave->nChannels == 1 || wave->nChannels == 2);
}
/* The rate or its half or quarter, as many channels or one, in 8 or 16 bits or as floating point. */
static BOOL gives(const object *self, const DMO_MEDIA_TYPE *type)
{
	const WAVEFORMATEX *const wave = (const WAVEFORMATEX *)type->pbFormat;
	const DWORD rate = self->in.nSamplesPerSec;
	if (!has_wave(type) || !wave->nChannels || wave->nChannels > self->in.nChannels || (wave->nSamplesPerSec != rate && wave->nSamplesPerSec != rate / 2 && wave->nSamplesPerSec != rate / 4))
		return FALSE;
	return IsEqualGUID(&type->subtype, &MEDIASUBTYPE_IEEE_FLOAT) ? wave->wBitsPerSample == 32 : IsEqualGUID(&type->subtype, &MEDIASUBTYPE_PCM) && (wave->wBitsPerSample == 8 || wave->wBitsPerSample == 16);
}

static HRESULT set_type(object *self, int side, DWORD stream, const DMO_MEDIA_TYPE *type, DWORD flags)
{
	DMO_MEDIA_TYPE copy;
	if (stream)
		return DMO_E_INVALIDSTREAMINDEX;
	if (flags & ~(DWORD)(DMO_SET_TYPEF_TEST_ONLY | DMO_SET_TYPEF_CLEAR))
		return E_INVALIDARG;
	if (flags & DMO_SET_TYPEF_CLEAR) {
		EnterCriticalSection(&self->lock);
		if (self->set[side])
			MoFreeMediaType(&self->types[side]);
		self->set[side] = FALSE;
		restart(self);
		LeaveCriticalSection(&self->lock);
		return S_OK;
	}
	if (side && !self->set[0])
		return DMO_E_TYPE_NOT_SET;
	if (!type)
		return E_POINTER;
	if (side ? !gives(self, type) : !takes(type))
		return DMO_E_TYPE_NOT_ACCEPTED;
	if (flags & DMO_SET_TYPEF_TEST_ONLY)
		return S_OK;
	const HRESULT status = MoCopyMediaType(&copy, type);
	if (FAILED(status))
		return status;
	EnterCriticalSection(&self->lock);
	if (self->set[side])
		MoFreeMediaType(&self->types[side]);
	self->types[side] = copy;
	self->set[side] = TRUE;
	*(side ? &self->out : &self->in) = *(const WAVEFORMATEX *)copy.pbFormat;
	restart(self);
	LeaveCriticalSection(&self->lock);
	return S_OK;
}
static HRESULT WINAPI object_set_input(IMediaObject *self, DWORD stream, const DMO_MEDIA_TYPE *type, DWORD flags) { return set_type(object_of(self), 0, stream, type, flags); }
static HRESULT WINAPI object_set_output(IMediaObject *self, DWORD stream, const DMO_MEDIA_TYPE *type, DWORD flags) { return set_type(object_of(self), 1, stream, type, flags); }

static HRESULT current(object *self, int side, DWORD stream, DMO_MEDIA_TYPE *out)
{
	return stream ? DMO_E_INVALIDSTREAMINDEX : !self->set[side] ? DMO_E_TYPE_NOT_SET : out ? MoCopyMediaType(out, &self->types[side]) : E_POINTER;
}
static HRESULT WINAPI object_current_input(IMediaObject *self, DWORD stream, DMO_MEDIA_TYPE *out) { return current(object_of(self), 0, stream, out); }
static HRESULT WINAPI object_current_output(IMediaObject *self, DWORD stream, DMO_MEDIA_TYPE *out) { return current(object_of(self), 1, stream, out); }

static BOOL ready(const object *self) { return self->set[0] && self->set[1]; }
/* What every second or fourth sound of a frame is taken for. */
static int skip_of(const object *self) { return (int)(self->in.nSamplesPerSec / self->out.nSamplesPerSec); }

static HRESULT WINAPI object_input_size(IMediaObject *self, DWORD stream, DWORD *size, DWORD *ahead, DWORD *alignment)
{
	(void)ahead;
	if (stream)
		return DMO_E_INVALIDSTREAMINDEX;
	if (!ready(object_of(self)))
		return DMO_E_TYPE_NOT_SET;
	if (size)
		*size = 1;
	if (alignment)
		*alignment = 1;
	return S_OK;
}
static HRESULT WINAPI object_output_size(IMediaObject *self, DWORD stream, DWORD *size, DWORD *alignment)
{
	const object *const mine = object_of(self);
	if (stream)
		return DMO_E_INVALIDSTREAMINDEX;
	if (!ready(mine))
		return DMO_E_TYPE_NOT_SET;
	if (size)
		*size = (DWORD)(LAYER3_MOST / 2 / skip_of(mine) * mine->out.nBlockAlign);
	if (alignment)
		*alignment = 1;
	return S_OK;
}
static HRESULT WINAPI object_latency(IMediaObject *self, DWORD stream, REFERENCE_TIME *out) { return (void)self, (void)stream, (void)out, E_NOTIMPL; }
static HRESULT WINAPI object_set_latency(IMediaObject *self, DWORD stream, REFERENCE_TIME most) { return (void)self, (void)stream, (void)most, E_NOTIMPL; }

/* ---- the sounds ---- */

static HRESULT WINAPI object_flush(IMediaObject *self)
{
	object *const mine = object_of(self);
	EnterCriticalSection(&mine->lock);
	restart(mine);
	LeaveCriticalSection(&mine->lock);
	return S_OK;
}
static HRESULT WINAPI object_gap(IMediaObject *self, DWORD stream) { return stream ? DMO_E_INVALIDSTREAMINDEX : !ready(object_of(self)) ? DMO_E_TYPE_NOT_SET : S_OK; }
static HRESULT WINAPI object_resources(IMediaObject *self) { return (void)self, S_OK; }
static HRESULT WINAPI object_input_status(IMediaObject *self, DWORD stream, DWORD *flags)
{
	const object *const mine = object_of(self);
	if (stream)
		return DMO_E_INVALIDSTREAMINDEX;
	if (!flags)
		return E_POINTER;
	if (!ready(mine))
		return DMO_E_TYPE_NOT_SET;
	*flags = mine->given ? 0 : DMO_INPUT_STATUSF_ACCEPT_DATA;
	return S_OK;
}

static HRESULT WINAPI object_input(IMediaObject *self, DWORD stream, IMediaBuffer *buffer, DWORD flags, REFERENCE_TIME start, REFERENCE_TIME length)
{
	object *const mine = object_of(self);
	HRESULT status = S_OK;
	(void)length;
	if (stream)
		return DMO_E_INVALIDSTREAMINDEX;
	if (!buffer)
		return E_POINTER;
	EnterCriticalSection(&mine->lock);
	if (!ready(mine))
		status = DMO_E_TYPE_NOT_SET;
	else if (mine->given)
		status = DMO_E_NOTACCEPTING;
	else {
		IMediaBuffer_AddRef(buffer);
		mine->given = buffer;
		mine->read = 0;
		if (flags & DMO_INPUT_DATA_BUFFERF_TIME) {
			mine->since = start;
			mine->gone = 0;
		}
	}
	LeaveCriticalSection(&mine->lock);
	return status;
}

static BOOL hold(object *self, const BYTE *from, DWORD count)
{
	if (count > self->held_room - self->held_size) {
		const DWORD room = self->held_size + count;
		BYTE *const more = room < count ? NULL : self->held ? HeapReAlloc(GetProcessHeap(), 0, self->held, room) : HeapAlloc(GetProcessHeap(), 0, room);
		if (!more)
			return FALSE;
		self->held = more;
		self->held_room = room;
	}
	memcpy(self->held + self->held_size, from, count);
	self->held_size += count;
	return TRUE;
}

/* The sounds of the frame from the first one on, as the program wants them. */
static BYTE *write_sounds(const object *self, const layer3_frame *frame, DWORD first, DWORD count, BYTE *out)
{
	const int wide = self->out.nChannels;
	for (DWORD index = first; index < count; ++index)
		for (int channel = 0; channel < wide; ++channel) {
			const SHORT *const at = self->sounds + index * frame->channels;
			const int value = wide < frame->channels ? (at[0] + at[1]) / 2 : at[min(channel, frame->channels - 1)];
			if (self->out.wBitsPerSample == 32) {
				const float real = value / 32768.0f;
				memcpy(out, &real, sizeof real);
			} else if (self->out.wBitsPerSample == 16)
				memcpy(out, &(SHORT){(SHORT)value}, sizeof(SHORT));
			else
				*out = (BYTE)((value >> 8) + 128);
			out += self->out.wBitsPerSample / 8;
		}
	return out;
}

static REFERENCE_TIME time_of(const object *self, ULONGLONG sounds) { return (REFERENCE_TIME)((sounds * 10000000 + self->out.nSamplesPerSec / 2) / self->out.nSamplesPerSec); }

/* All the whole frames there is room for. The rest of a buffer that no frame ends in is kept for the next. */
static HRESULT produce(object *self, DMO_OUTPUT_DATA_BUFFER *to)
{
	BYTE *bytes, *out, *end;
	DWORD size, room, read = 0;
	const int skip = skip_of(self);
	layer3_frame frame;
	HRESULT status = S_FALSE;
	to->dwStatus = 0;
	if (!self->given)
		return S_FALSE;
	if (FAILED(status = IMediaBuffer_GetMaxLength(to->pBuffer, &room)) || FAILED(status = IMediaBuffer_GetBufferAndLength(to->pBuffer, &out, NULL)))
		return status;
	if (!self->read) {
		if (FAILED(status = IMediaBuffer_GetBufferAndLength(self->given, &bytes, &size)))
			return status;
		if (!hold(self, bytes, size))
			return E_OUTOFMEMORY;
		self->read = 1;
	}
	end = out;
	for (;;) {
		while (read + 4 <= self->held_size && !layer3_read(self->held + read, &frame))
			++read;
		if (read + 4 > self->held_size || read + frame.size > self->held_size) {
			drop_buffer(self);
			break;
		}
		const DWORD count = frame.count / skip;
		if (room - (DWORD)(end - out) < count * self->out.nBlockAlign) {
			to->dwStatus = DMO_OUTPUT_DATA_BUFFERF_INCOMPLETE | DMO_OUTPUT_DATA_BUFFERF_SYNCPOINT;
			break;
		}
		layer3_decode(&self->reader, &frame, self->held + read, skip, self->sounds);
		read += frame.size;
		const DWORD late = min(self->late / skip, count);
		self->late -= late * skip;
		end = write_sounds(self, &frame, late, count, end);
	}
	self->held_size -= read;
	memmove(self->held, self->held + read, self->held_size);
	if (end == out)
		return S_FALSE;
	const ULONGLONG now = self->gone + (end - out) / self->out.nBlockAlign;
	to->dwStatus |= DMO_OUTPUT_DATA_BUFFERF_SYNCPOINT | DMO_OUTPUT_DATA_BUFFERF_TIME | DMO_OUTPUT_DATA_BUFFERF_TIMELENGTH;
	to->rtTimestamp = self->since + time_of(self, self->gone);
	to->rtTimelength = self->since + time_of(self, now) - to->rtTimestamp;
	self->gone = now;
	return IMediaBuffer_SetLength(to->pBuffer, (DWORD)(end - out));
}

static HRESULT WINAPI object_output(IMediaObject *self, DWORD flags, DWORD count, DMO_OUTPUT_DATA_BUFFER *out, DWORD *status)
{
	object *const mine = object_of(self);
	if (flags & ~(DWORD)DMO_PROCESS_OUTPUT_DISCARD_WHEN_NO_BUFFER || count != 1)
		return E_INVALIDARG;
	if (!out || !status)
		return E_POINTER;
	*status = 0;
	EnterCriticalSection(&mine->lock);
	HRESULT result = !ready(mine) ? DMO_E_TYPE_NOT_SET : S_FALSE;
	if (result == S_FALSE && out->pBuffer)
		result = produce(mine, out);
	else if (result == S_FALSE && flags)
		drop_buffer(mine);
	LeaveCriticalSection(&mine->lock);
	return result;
}

static HRESULT WINAPI object_lock(IMediaObject *self, LONG lock)
{
	if (lock)
		EnterCriticalSection(&object_of(self)->lock);
	else
		LeaveCriticalSection(&object_of(self)->lock);
	return S_OK;
}

static const IMediaObjectVtbl object_table = {object_query, object_reference, object_release, object_streams, object_stream_about, object_stream_about, object_input_type, object_output_type, object_set_input,
	object_set_output, object_current_input, object_current_output, object_input_size, object_output_size, object_latency, object_set_latency, object_flush, object_gap, object_resources, object_resources,
	object_input_status, object_input, object_output, object_lock};

/* ---- the class ---- */

static HRESULT WINAPI factory_query(IClassFactory *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IClassFactory) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}
static ULONG WINAPI factory_reference(IClassFactory *self) { return (void)self, 2; }
static HRESULT WINAPI factory_make(IClassFactory *self, IUnknown *outer, REFIID iid, void **out)
{
	(void)self;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (outer)
		return CLASS_E_NOAGGREGATION;
	object *const made = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	made->face.lpVtbl = (IMediaObjectVtbl *)&object_table;
	made->references = 1;
	InitializeCriticalSection(&made->lock);
	layer3_prepare();
	restart(made);
	InterlockedIncrement(&objects);
	const HRESULT status = object_query(&made->face, iid, out);
	object_release(&made->face);
	return status;
}
static HRESULT WINAPI factory_lock(IClassFactory *self, BOOL lock) { return (void)self, lock ? InterlockedIncrement(&objects) : InterlockedDecrement(&objects), S_OK; }
static const IClassFactoryVtbl factory_table = {factory_query, factory_reference, factory_reference, factory_make, factory_lock};
static IClassFactory factory = {(IClassFactoryVtbl *)&factory_table};

__declspec(dllexport) HRESULT WINAPI DllGetClassObject(REFCLSID id, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return IsEqualGUID(id, &layer3_object) ? factory_query(&factory, iid, out) : CLASS_E_CLASSNOTAVAILABLE;
}
__declspec(dllexport) HRESULT WINAPI DllCanUnloadNow(void) { return objects ? S_FALSE : S_OK; }
__declspec(dllexport) HRESULT WINAPI DllRegisterServer(void) { return S_OK; }
__declspec(dllexport) HRESULT WINAPI DllUnregisterServer(void) { return S_OK; }

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved)
{
	(void)reserved;
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(module);
	return TRUE;
}
