/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Animation sets: the keys that say where frames are at certain times, as given or in a block that can be kept in a file. */
#include "d3dx.h"

enum { SCALE, ROTATION, TRANSLATION, PARTS };

/* A rotation fills all four values, the others three. Times are in ticks. */
typedef struct {
	float time, value[4];
} moment;

typedef struct {
	UINT count;
	moment *keys;
} moments;

typedef struct {
	char *name;
	moments parts[PARTS];
} animation;

typedef struct {
	/* The compressed set has the same first functions, and others after them. */
	union {
		ID3DXKeyframedAnimationSet keyframed;
		ID3DXCompressedAnimationSet compressed;
	};
	LONG references;
	char *name;
	double ticks, period;
	D3DXPLAYBACK_TYPE playback;
	UINT count, room, call_count;
	animation *list;
	D3DXKEY_CALLBACK *calls;
	ID3DXBuffer *data;
} animation_set;

#define SELF(iface) ((animation_set *)(iface))

static void *copy_block(const void *from, size_t size)
{
	void *const out = ALLOC(MAX(size, 1));
	if (out && size)
		memcpy(out, from, size);
	return out;
}

/* How long the set plays before it begins again: until its last key, and back when it goes both ways. */
static void find_period(animation_set *own)
{
	float last = 0;
	for (UINT index = 0; index < own->call_count; ++index)
		last = MAX(last, own->calls[index].Time);
	for (UINT index = 0; index < own->count; ++index)
		for (UINT part = 0; part < PARTS; ++part) {
			const moments *const list = &own->list[index].parts[part];
			if (list->count)
				last = MAX(last, list->keys[list->count - 1].time);
		}
	/* A set that stands still lasts a second. */
	own->period = (last > 0 ? last / own->ticks : 1) * (own->playback == D3DXPLAY_PINGPONG ? 2 : 1);
}

static void free_animation(animation *own)
{
	FREE(own->name);
	for (UINT part = 0; part < PARTS; ++part)
		FREE(own->parts[part].keys);
	memset(own, 0, sizeof *own);
}

static ULONG STDMETHODCALLTYPE set_AddRef(ID3DXKeyframedAnimationSet *iface)
{
	return InterlockedIncrement(&SELF(iface)->references);
}

static ULONG STDMETHODCALLTYPE set_Release(ID3DXKeyframedAnimationSet *iface)
{
	animation_set *const self = SELF(iface);
	const LONG left = InterlockedDecrement(&self->references);
	if (left)
		return left;
	for (UINT index = 0; index < self->count; ++index)
		free_animation(&self->list[index]);
	if (self->data)
		ID3DXBuffer_Release(self->data);
	FREE(self->list);
	FREE(self->calls);
	FREE(self->name);
	FREE(self);
	return 0;
}

static HRESULT STDMETHODCALLTYPE set_QueryInterface(ID3DXKeyframedAnimationSet *iface, REFIID riid, void **out)
{
	if (!IsEqualIID(riid, &IID_IUnknown) && !IsEqualIID(riid, &IID_ID3DXAnimationSet) &&
		!IsEqualIID(riid, SELF(iface)->data ? &IID_ID3DXCompressedAnimationSet : &IID_ID3DXKeyframedAnimationSet)) {
		*out = NULL;
		return E_NOINTERFACE;
	}
	set_AddRef(iface);
	*out = iface;
	return S_OK;
}

static const char *STDMETHODCALLTYPE set_GetName(ID3DXKeyframedAnimationSet *iface)
{
	return SELF(iface)->name;
}

static double STDMETHODCALLTYPE set_GetPeriod(ID3DXKeyframedAnimationSet *iface)
{
	return SELF(iface)->period;
}

static double STDMETHODCALLTYPE set_GetPeriodicPosition(ID3DXKeyframedAnimationSet *iface, double position)
{
	const animation_set *const self = SELF(iface);
	if (self->playback == D3DXPLAY_ONCE)
		return position < 0 ? 0 : MIN(position, self->period);
	return self->period > 0 ? position - floor(position / self->period) * self->period : 0;
}

static UINT STDMETHODCALLTYPE set_GetNumAnimations(ID3DXKeyframedAnimationSet *iface)
{
	return SELF(iface)->count;
}

static HRESULT STDMETHODCALLTYPE set_GetAnimationNameByIndex(ID3DXKeyframedAnimationSet *iface, UINT index, const char **name)
{
	const animation_set *const self = SELF(iface);
	if (!name)
		return D3DERR_INVALIDCALL;
	if (index >= self->count)
		return E_FAIL;
	*name = self->list[index].name;
	return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE set_GetAnimationIndexByName(ID3DXKeyframedAnimationSet *iface, const char *name, UINT *out)
{
	const animation_set *const self = SELF(iface);
	if (!name || !out)
		return D3DERR_INVALIDCALL;
	for (UINT index = 0; index < self->count; ++index)
		if (!strcmp(self->list[index].name, name)) {
			*out = index;
			return D3D_OK;
		}
	return D3DERR_NOTFOUND;
}

/* The value at a time in ticks; before the first key and after the last it is theirs. */
static void value_at(const moments *list, float time, BOOL turns, float out[4])
{
	UINT low = 0, high = list->count;
	while (low < high) {
		const UINT middle = (low + high) / 2;
		if (list->keys[middle].time <= time)
			low = middle + 1;
		else
			high = middle;
	}
	const moment *const from = &list->keys[low ? low - 1 : 0], *const to = &list->keys[low < list->count ? low : list->count - 1];
	const float part = to->time > from->time ? (time - from->time) / (to->time - from->time) : 0;
	float first = 1 - part, second = part;
	if (turns && part > 0) {
		/* Between two rotations it goes the way their signs say, which is not always the shorter one. */
		const float between = from->value[0] * to->value[0] + from->value[1] * to->value[1] + from->value[2] * to->value[2] + from->value[3] * to->value[3];
		if (fabs(between) < 0.9999) {
			const double angle = acos(between), whole = sin(angle);
			first = (float)(sin(angle * (1 - part)) / whole);
			second = (float)(sin(angle * part) / whole);
		}
	}
	for (UINT index = 0; index < 4; ++index)
		out[index] = from->value[index] * first + to->value[index] * second;
}
