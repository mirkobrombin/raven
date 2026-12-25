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
