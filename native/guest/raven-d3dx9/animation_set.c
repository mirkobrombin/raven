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
