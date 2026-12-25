/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The effects of a buffer: the media objects its sounds pass through, one after the other, before they are mixed. The buffer's own memory
 * stays as the program filled it; what the objects make of it is kept beside, processed only as far ahead of the cursor as is mixed, so a
 * program that streams into the buffer is heard with what it wrote last. */
#include "dsound_private.h"
#include <mediaobj.h>
#include <uuids.h>

struct effect_path {
	DWORD count;
	BYTE *memory;
	/* The frame the cursor was left at, and how many from there on are processed. */
	DWORD begin, ahead;
	struct {
		GUID id;
		IMediaObject *object;
		IMediaObjectInPlace *in_place;
	} each[];
};

void effects_free(effect_path *path)
{
	if (!path)
		return;
	for (DWORD index = 0; index < path->count; index++) {
		if (path->each[index].in_place)
			IMediaObjectInPlace_Release(path->each[index].in_place);
		if (path->each[index].object)
			IMediaObject_Release(path->each[index].object);
	}
	FREE(path->memory);
	FREE(path);
}

/* One object of the path, in the buffer's format; its answer is one of the results SetFX tells. */
static DWORD effect_make(effect_path *path, DWORD index, const GUID *id, const buffer_data *data)
{
	WAVEFORMATEX format = data->format.Format;
	format.wFormatTag = data->is_float ? WAVE_FORMAT_IEEE_FLOAT : WAVE_FORMAT_PCM;
	format.cbSize = 0;
	const DMO_MEDIA_TYPE type = {MEDIATYPE_Audio, data->is_float ? MEDIASUBTYPE_IEEE_FLOAT : MEDIASUBTYPE_PCM, TRUE, FALSE, format.nBlockAlign,
		FORMAT_WaveFormatEx, NULL, sizeof(format), (BYTE *)&format};
	IMediaObject *object;
	path->each[index].id = *id;
	if (FAILED(CoCreateInstance(id, NULL, CLSCTX_INPROC_SERVER, &IID_IMediaObject, (void **)&object)))
		return DSFXR_UNKNOWN;
	path->each[index].object = object;
	if (FAILED(IMediaObject_QueryInterface(object, &IID_IMediaObjectInPlace, (void **)&path->each[index].in_place)) ||
		IMediaObject_SetInputType(object, 0, &type, 0) != S_OK || IMediaObject_SetOutputType(object, 0, &type, 0) != S_OK)
		return DSFXR_FAILED;
	return DSFXR_LOCSOFTWARE;
}

HRESULT effects_make(const buffer_data *data, const DSEFFECTDESC *effects, DWORD count, DWORD *results, effect_path **out)
{
	effect_path *path = ALLOC(offsetof(effect_path, each) + count * sizeof(path->each[0]));
	*out = NULL;
	if (!path)
		return DSERR_OUTOFMEMORY;
	path->count = count;
	path->memory = ALLOC(data->size);
	HRESULT status = path->memory ? DS_OK : DSERR_OUTOFMEMORY;
	for (DWORD index = 0; index < count && status != DSERR_OUTOFMEMORY; index++) {
		const DWORD result = effect_make(path, index, &effects[index].guidDSFXClass, data);
		if (results)
			results[index] = result;
		if (result != DSFXR_LOCSOFTWARE)
			status = DSERR_FXUNAVAILABLE;
	}
	if (FAILED(status))
		effects_free(path);
	else
		*out = path;
	return status;
}

HRESULT effects_find(const effect_path *path, const GUID *id, DWORD index, const GUID *iid, void **out)
{
	for (DWORD at = 0; path && at < path->count; at++)
		if ((same_guid(id, &GUID_All_Objects) || same_guid(id, &path->each[at].id)) && !index--)
			return IMediaObject_QueryInterface(path->each[at].object, iid, out);
	return DSERR_OBJECTNOTFOUND;
}

/* Processes up to `frames` from the frame of the cursor on, going round in a looping buffer, and answers where they are. */
const BYTE *effects_ahead(effect_path *path, const buffer_data *data, DWORD frame, UINT64 frames, BOOL looping)
{
	const DWORD block = data->format.Format.nBlockAlign, size = data->size / block, whole = looping ? size : size - frame;
	if (path->begin != frame)
		path->ahead = 0;
	path->begin = frame;
	const DWORD wanted = frames < whole ? (DWORD)frames : whole;
	while (path->ahead < wanted) {
		const DWORD at = (frame + path->ahead) % size;
		DWORD count = wanted - path->ahead;
		if (count > size - at)
			count = size - at;
		BYTE *const sounds = path->memory + (SIZE_T)at * block;
		memcpy(sounds, data->memory + (SIZE_T)at * block, (SIZE_T)count * block);
		for (DWORD index = 0; index < path->count; index++)
			IMediaObjectInPlace_Process(path->each[index].in_place, count * block, sounds, 0, DMO_INPLACE_NORMAL);
		path->ahead += count;
	}
	return path->memory;
}

/* The cursor went on by `frames`, to `frame`. */
void effects_passed(effect_path *path, DWORD frame, UINT64 frames)
{
	path->ahead = frames < path->ahead ? path->ahead - (DWORD)frames : 0;
	path->begin = frame;
}
