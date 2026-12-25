/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The sound of a film, copied into buffers of the program. */
#include "amstream.h"

/* ---- IAudioData ---- */

typedef struct {
	IAudioData face;
	LONG references;
	WAVEFORMATEX format;
	DWORD size, actual;
	BYTE *bytes;
	BOOL own;
} audio_data;

static audio_data *data_of(IAudioData *self) { return CONTAINING_RECORD(self, audio_data, face); }

static HRESULT WINAPI data_query(IAudioData *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IMemoryData) || same(iid, &IID_IAudioData) ? self : NULL;
	return *out ? InterlockedIncrement(&data_of(self)->references), S_OK : E_NOINTERFACE;
}
static ULONG WINAPI data_reference(IAudioData *self) { return InterlockedIncrement(&data_of(self)->references); }
static void drop_bytes(audio_data *self)
{
	if (self->own)
		CoTaskMemFree(self->bytes);
	self->own = FALSE;
	self->bytes = NULL;
}
static ULONG WINAPI data_release(IAudioData *self)
{
	const ULONG left = InterlockedDecrement(&data_of(self)->references);
	if (!left) {
		drop_bytes(data_of(self));
		LocalFree(data_of(self));
	}
	return left;
}
static HRESULT WINAPI data_set(IAudioData *self, DWORD size, BYTE *bytes, DWORD flags)
{
	audio_data *const mine = data_of(self);
	if (!size || flags)
		return E_INVALIDARG;
	drop_bytes(mine);
	mine->size = size;
	mine->actual = 0;
	if (!(mine->bytes = bytes)) {
		if (!(mine->bytes = CoTaskMemAlloc(size)))
			return mine->size = 0, E_OUTOFMEMORY;
		mine->own = TRUE;
	}
	return S_OK;
}
static HRESULT WINAPI data_get(IAudioData *self, DWORD *size, BYTE **bytes, DWORD *actual)
{
	const audio_data *const mine = data_of(self);
	if (!mine->bytes)
		return MS_E_NOTINIT;
	if (size)
		*size = mine->size;
	if (bytes)
		*bytes = mine->bytes;
	if (actual)
		*actual = mine->actual;
	return S_OK;
}
static HRESULT WINAPI data_set_actual(IAudioData *self, DWORD actual)
{
	if (actual > data_of(self)->size)
		return E_INVALIDARG;
	data_of(self)->actual = actual;
	return S_OK;
}
static HRESULT WINAPI data_format(IAudioData *self, WAVEFORMATEX *out) { return out ? (*out = data_of(self)->format, S_OK) : E_POINTER; }
static HRESULT WINAPI data_set_format(IAudioData *self, const WAVEFORMATEX *format)
{
	if (!format)
		return E_POINTER;
	if (format->wFormatTag != WAVE_FORMAT_PCM)
		return E_INVALIDARG;
	data_of(self)->format = *format;
	return S_OK;
}
static IAudioDataVtbl data_table = {data_query, data_reference, data_release, data_set, data_get, data_set_actual, data_format, data_set_format};

HRESULT make_audio_data(REFIID iid, void **out)
{
	const WAVEFORMATEX usual = {WAVE_FORMAT_PCM, 1, 11025, 11025 * 2, 2, 16, 0};
	audio_data *const made = LocalAlloc(LPTR, sizeof *made);
	HRESULT status;
	if (!made)
		return E_OUTOFMEMORY;
	made->face.lpVtbl = &data_table;
	made->references = 1;
	made->format = usual;
	status = IAudioData_QueryInterface(&made->face, iid, out);
	IAudioData_Release(&made->face);
	return status;
}

/* ---- the stream ---- */

typedef struct {
	channel channel;
	IAudioMediaStream face;
	/* What the program asked for; no channels before. */
	WAVEFORMATEX format;
} sounds;

typedef struct {
	sample sample;
	IAudioData *data;
} sound_sample;

CHANNEL_FACE(sounds, IAudioMediaStream, face)
SAMPLE_FACE(IAudioStreamSample, sound)

static BOOL same_format(const WAVEFORMATEX *left, const WAVEFORMATEX *right)
{
	return left->wFormatTag == right->wFormatTag && left->nChannels == right->nChannels && left->nSamplesPerSec == right->nSamplesPerSec &&
		left->wBitsPerSample == right->wBitsPerSample;
}

static BOOL accepts(channel *self, const AM_MEDIA_TYPE *type)
{
	const WAVEFORMATEX *const wanted = &((const sounds *)self)->format, *const format = (const WAVEFORMATEX *)type->pbFormat;
	return same(&type->majortype, &MEDIATYPE_Audio) && same(&type->formattype, &FORMAT_WaveFormatEx) && type->cbFormat >= sizeof(PCMWAVEFORMAT) &&
		format->wFormatTag == WAVE_FORMAT_PCM && format->nAvgBytesPerSec && (!wanted->nChannels || same_format(wanted, format));
}

static HRESULT offer(channel *self, ULONG index, AM_MEDIA_TYPE *out)
{
	const WAVEFORMATEX *const wanted = &((const sounds *)self)->format;
	const AM_MEDIA_TYPE type = {.majortype = MEDIATYPE_Audio, .subtype = MEDIASUBTYPE_PCM, .bFixedSizeSamples = TRUE, .lSampleSize = wanted->nBlockAlign,
		.formattype = FORMAT_WaveFormatEx, .cbFormat = sizeof *wanted, .pbFormat = (BYTE *)wanted};
	return index || !wanted->nChannels ? VFW_S_NO_MORE_ITEMS : copy_type(out, &type);
}

static HRESULT fill(channel *self, sample *to, IMediaSample *from, STREAM_TIME start, STREAM_TIME end, LONG *used)
{
	const LONGLONG speed = ((const WAVEFORMATEX *)self->pin->type.pbFormat)->nAvgBytesPerSec;
	IAudioData *const data = ((sound_sample *)to)->data;
	BYTE *bytes, *target;
	DWORD size;
	LONG part;
	HRESULT status = IMediaSample_GetPointer(from, &bytes);
	(void)end;
	if (FAILED(status) || FAILED(status = IAudioData_GetInfo(data, &size, &target, NULL)))
		return status;
	if (!to->filled)
		to->start = start + *used * (LONGLONG)10000000 / speed;
	part = min(IMediaSample_GetActualDataLength(from) - *used, (LONG)size - to->filled);
	memcpy(target + to->filled, bytes + *used, part);
	to->filled += part;
	*used += part;
	to->end = start + *used * (LONGLONG)10000000 / speed;
	if ((DWORD)to->filled < size)
		return S_FALSE;
	return IAudioData_SetActual(data, size);
}

static HRESULT finish(sample *to) { return to->filled ? IAudioData_SetActual(((sound_sample *)to)->data, to->filled) : S_FALSE; }

static HRESULT WINAPI sound_data(IAudioStreamSample *self, IAudioData **out)
{
	if (!out)
		return E_POINTER;
	*out = ((sound_sample *)self)->data;
	IAudioData_AddRef(*out);
	return S_OK;
}
static IAudioStreamSampleVtbl sound_table = {sound_query, sound_reference, sound_release, sound_stream, sound_times, sound_set_times, sound_update,
	sound_status, sound_data};

static void drop_sound(sample *self) { IAudioData_Release(((sound_sample *)self)->data); }

static HRESULT make_sound(channel *self, IAudioData *data, IAudioStreamSample **out)
{
	sound_sample *const made = LocalAlloc(LPTR, sizeof *made);
	*out = NULL;
	if (!made)
		return E_OUTOFMEMORY;
	begin_sample(&made->sample, &sound_table, self, drop_sound);
	made->data = data;
	IAudioData_AddRef(data);
	*out = (IAudioStreamSample *)made;
	return S_OK;
}

static HRESULT WINAPI face_format(IAudioMediaStream *self, WAVEFORMATEX *out)
{
	const pin *const input = of_face(self)->channel.pin;
	if (!out)
		return E_POINTER;
	if (!input || !input->peer)
		return MS_E_NOSTREAM;
	memset(out, 0, sizeof *out);
	memcpy(out, input->type.pbFormat, min(input->type.cbFormat, sizeof *out));
	out->cbSize = 0;
	return S_OK;
}
static HRESULT WINAPI face_set_format(IAudioMediaStream *self, const WAVEFORMATEX *format)
{
	WAVEFORMATEX now;
	if (!format)
		return E_POINTER;
	if (format->wFormatTag != WAVE_FORMAT_PCM || !format->nChannels || (SUCCEEDED(face_format(self, &now)) && !same_format(&now, format)))
		return E_INVALIDARG;
	of_face(self)->format = *format;
	of_face(self)->format.cbSize = 0;
	return S_OK;
}
static HRESULT WINAPI face_sample(IAudioMediaStream *self, IAudioData *data, DWORD flags, IAudioStreamSample **out)
{
	if (!out || !data)
		return E_POINTER;
	return flags ? E_INVALIDARG : make_sound(&of_face(self)->channel, data, out);
}
static IAudioMediaStreamVtbl face_table = {face_query, face_reference, face_release, face_film, face_about, face_same, face_allocate, face_share, face_end,
	face_format, face_set_format, face_sample};

/* A sample without a buffer of the program holds a second of sound. */
static HRESULT make_sample(channel *self, DWORD flags, IStreamSample **out)
{
	WAVEFORMATEX format;
	IAudioData *data;
	HRESULT status = face_format(&((sounds *)self)->face, &format);
	(void)flags;
	*out = NULL;
	if (FAILED(status) || FAILED(status = make_audio_data(&IID_IAudioData, (void **)&data)))
		return status;
	IAudioData_SetFormat(data, &format);
	if (SUCCEEDED(status = IAudioData_SetBuffer(data, format.nAvgBytesPerSec, NULL, 0)))
		status = make_sound(self, data, (IAudioStreamSample **)out);
	IAudioData_Release(data);
	return status;
}

static HRESULT query(channel *self, REFIID iid, void **out)
{
	if (!same(iid, &IID_IUnknown) && !same(iid, &IID_IMediaStream) && !same(iid, &IID_IAudioMediaStream))
		return E_NOINTERFACE;
	*out = &((sounds *)self)->face;
	reference_channel(self);
	return S_OK;
}

static void destroy(channel *self) { (void)self; }

static const channel_class sound_class = {accepts, offer, fill, finish, make_sample, query, destroy};

HRESULT make_sound_channel(REFGUID purpose, STREAM_TYPE type, channel **out)
{
	sounds *const made = LocalAlloc(LPTR, sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	begin_channel(&made->channel, &sound_class, purpose, type);
	made->face.lpVtbl = &face_table;
	*out = &made->channel;
	return S_OK;
}
