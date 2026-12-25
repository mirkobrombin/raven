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

static HRESULT STDMETHODCALLTYPE set_GetSRT(ID3DXKeyframedAnimationSet *iface, double position, UINT index, D3DXVECTOR3 *scale, D3DXQUATERNION *rotation,
	D3DXVECTOR3 *translation)
{
	const animation_set *const self = SELF(iface);
	float value[4];
	if (index >= self->count)
		return D3DERR_INVALIDCALL;
	if (self->playback == D3DXPLAY_PINGPONG && position > self->period / 2)
		position = self->period - position;
	const moments *const parts = self->list[index].parts;
	const float time = (float)(position * self->ticks);
	if (scale) {
		*scale = (D3DXVECTOR3){1, 1, 1};
		if (parts[SCALE].count) {
			value_at(&parts[SCALE], time, FALSE, value);
			*scale = (D3DXVECTOR3){value[0], value[1], value[2]};
		}
	}
	if (translation) {
		*translation = (D3DXVECTOR3){0, 0, 0};
		if (parts[TRANSLATION].count) {
			value_at(&parts[TRANSLATION], time, FALSE, value);
			*translation = (D3DXVECTOR3){value[0], value[1], value[2]};
		}
	}
	if (rotation) {
		D3DXQuaternionIdentity(rotation);
		if (parts[ROTATION].count) {
			/* Keys turn the other way round than the quaternions of the library's functions do. */
			value_at(&parts[ROTATION], time, TRUE, value);
			const D3DXQUATERNION turned = {-value[0], -value[1], -value[2], value[3]};
			D3DXQuaternionNormalize(rotation, &turned);
		}
	}
	return D3D_OK;
}

/* When the call of this number in one period is due, counted from the period's start; the way back has the same calls in reverse order. */
static double call_time(const animation_set *own, UINT at, const D3DXKEY_CALLBACK **out)
{
	const BOOL back = at >= own->call_count;
	const D3DXKEY_CALLBACK *const call = &own->calls[back ? 2 * own->call_count - 1 - at : at];
	*out = call;
	return back ? own->period - call->Time / own->ticks : call->Time / own->ticks;
}

static HRESULT STDMETHODCALLTYPE set_GetCallback(ID3DXKeyframedAnimationSet *iface, double position, DWORD flags, double *when, void **data)
{
	const animation_set *const self = SELF(iface);
	const BOOL once = self->playback == D3DXPLAY_ONCE, after = flags & D3DXCALLBACK_SEARCH_EXCLUDING_INITIAL_POSITION;
	const UINT count = self->call_count * (self->playback == D3DXPLAY_PINGPONG ? 2 : 1);
	const D3DXKEY_CALLBACK *call;
	if (!count)
		return D3DERR_NOTFOUND;
	const double start = once ? 0 : position - set_GetPeriodicPosition(iface, position), within = once ? position : position - start;
	if (flags & D3DXCALLBACK_SEARCH_BEHIND_INITIAL_POSITION) {
		for (UINT at = count; at--;) {
			const double time = call_time(self, at, &call);
			if (time < within || (!after && time == within)) {
				if (when)
					*when = start + time;
				if (data)
					*data = call->pCallbackData;
				return D3D_OK;
			}
		}
		if (once)
			return D3DERR_NOTFOUND;
		const double time = call_time(self, count - 1, &call);
		if (when)
			*when = start - self->period + time;
		if (data)
			*data = call->pCallbackData;
		return D3D_OK;
	}
	for (UINT at = 0; at < count; ++at) {
		const double time = call_time(self, at, &call);
		if (time > within || (!after && time == within)) {
			if (when)
				*when = start + time;
			if (data)
				*data = call->pCallbackData;
			return D3D_OK;
		}
	}
	/* Even a set that plays once names its first call again at its end, for one that asks from before the end. */
	if (once && (!after || position >= self->period))
		return D3DERR_NOTFOUND;
	const double time = call_time(self, 0, &call);
	if (when)
		*when = start + self->period + time;
	if (data)
		*data = call->pCallbackData;
	return D3D_OK;
}

static D3DXPLAYBACK_TYPE STDMETHODCALLTYPE set_GetPlaybackType(ID3DXKeyframedAnimationSet *iface)
{
	return SELF(iface)->playback;
}

static double STDMETHODCALLTYPE set_GetSourceTicksPerSecond(ID3DXKeyframedAnimationSet *iface)
{
	return SELF(iface)->ticks;
}

/* ---- the keys ---- */

static moments *part_of(ID3DXKeyframedAnimationSet *iface, UINT index, UINT part)
{
	return index < SELF(iface)->count ? &SELF(iface)->list[index].parts[part] : NULL;
}

/* A key as the program has it: a time and, after it, three values or four. */
static HRESULT get_keys(const moments *list, UINT first, UINT count, UINT values, float *out)
{
	if (!list || !out || first > list->count || count > list->count - first)
		return D3DERR_INVALIDCALL;
	for (UINT index = 0; index < count; ++index, out += values + 1)
		memcpy(out, &list->keys[first + index], (values + 1) * sizeof *out);
	return D3D_OK;
}

static HRESULT set_key(ID3DXKeyframedAnimationSet *iface, UINT index, UINT part, UINT key, UINT values, const float *from)
{
	moments *const list = part_of(iface, index, part);
	if (!list || !from || key >= list->count)
		return D3DERR_INVALIDCALL;
	memcpy(&list->keys[key], from, (values + 1) * sizeof *from);
	find_period(SELF(iface));
	return D3D_OK;
}

static HRESULT drop_key(ID3DXKeyframedAnimationSet *iface, UINT index, UINT part, UINT key)
{
	moments *const list = part_of(iface, index, part);
	if (!list || key >= list->count)
		return D3DERR_INVALIDCALL;
	memmove(&list->keys[key], &list->keys[key + 1], (--list->count - key) * sizeof *list->keys);
	find_period(SELF(iface));
	return D3D_OK;
}

#define KEYS(name, part, type, values) \
	static UINT STDMETHODCALLTYPE set_GetNum##name##Keys(ID3DXKeyframedAnimationSet *iface, UINT index) \
	{ \
		const moments *const list = part_of(iface, index, part); \
		return list ? list->count : 0; \
	} \
	static HRESULT STDMETHODCALLTYPE set_Get##name##Keys(ID3DXKeyframedAnimationSet *iface, UINT index, type *out) \
	{ \
		const moments *const list = part_of(iface, index, part); \
		return get_keys(list, 0, list ? list->count : 0, values, (float *)out); \
	} \
	static HRESULT STDMETHODCALLTYPE set_Get##name##Key(ID3DXKeyframedAnimationSet *iface, UINT index, UINT key, type *out) \
	{ \
		return get_keys(part_of(iface, index, part), key, 1, values, (float *)out); \
	} \
	static HRESULT STDMETHODCALLTYPE set_Set##name##Key(ID3DXKeyframedAnimationSet *iface, UINT index, UINT key, type *from) \
	{ \
		return set_key(iface, index, part, key, values, (const float *)from); \
	} \
	static HRESULT STDMETHODCALLTYPE set_Unregister##name##Key(ID3DXKeyframedAnimationSet *iface, UINT index, UINT key) \
	{ \
		return drop_key(iface, index, part, key); \
	}

KEYS(Scale, SCALE, D3DXKEY_VECTOR3, 3)
KEYS(Rotation, ROTATION, D3DXKEY_QUATERNION, 4)
KEYS(Translation, TRANSLATION, D3DXKEY_VECTOR3, 3)

static UINT STDMETHODCALLTYPE set_GetNumCallbackKeys(ID3DXKeyframedAnimationSet *iface)
{
	return SELF(iface)->call_count;
}

static HRESULT STDMETHODCALLTYPE set_GetCallbackKeys(ID3DXKeyframedAnimationSet *iface, D3DXKEY_CALLBACK *out)
{
	const animation_set *const self = SELF(iface);
	if (!out)
		return D3DERR_INVALIDCALL;
	memcpy(out, self->calls, self->call_count * sizeof *out);
	return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE set_GetCallbackKey(ID3DXKeyframedAnimationSet *iface, UINT key, D3DXKEY_CALLBACK *out)
{
	const animation_set *const self = SELF(iface);
	if (!out || key >= self->call_count)
		return D3DERR_INVALIDCALL;
	*out = self->calls[key];
	return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE set_SetCallbackKey(ID3DXKeyframedAnimationSet *iface, UINT key, D3DXKEY_CALLBACK *from)
{
	animation_set *const self = SELF(iface);
	if (!from || key >= self->call_count)
		return D3DERR_INVALIDCALL;
	self->calls[key] = *from;
	find_period(self);
	return D3D_OK;
}

static BOOL take_keys(moments *to, const void *from, UINT count, UINT values)
{
	const float *at = from;
	if (!count || !from)
		return TRUE;
	if (!(to->keys = ALLOC(count * sizeof *to->keys)))
		return FALSE;
	for (to->count = 0; to->count < count; ++to->count, at += values + 1)
		memcpy(&to->keys[to->count], at, (values + 1) * sizeof *at);
	return TRUE;
}

static HRESULT STDMETHODCALLTYPE set_RegisterAnimationSRTKeys(ID3DXKeyframedAnimationSet *iface, const char *name, UINT scales, UINT rotations,
	UINT translations, const D3DXKEY_VECTOR3 *scale, const D3DXKEY_QUATERNION *rotation, const D3DXKEY_VECTOR3 *translation, DWORD *out)
{
	animation_set *const self = SELF(iface);
	UINT taken;
	if (!name || self->count == self->room || SUCCEEDED(set_GetAnimationIndexByName(iface, name, &taken)))
		return D3DERR_INVALIDCALL;
	animation *const made = &self->list[self->count];
	made->name = copy_text(name);
	if (!made->name || !take_keys(&made->parts[SCALE], scale, scales, 3) || !take_keys(&made->parts[ROTATION], rotation, rotations, 4) ||
		!take_keys(&made->parts[TRANSLATION], translation, translations, 3)) {
		free_animation(made);
		return E_OUTOFMEMORY;
	}
	if (out)
		*out = self->count;
	++self->count;
	find_period(self);
	return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE set_UnregisterAnimation(ID3DXKeyframedAnimationSet *iface, UINT index)
{
	animation_set *const self = SELF(iface);
	if (index >= self->count)
		return D3DERR_INVALIDCALL;
	free_animation(&self->list[index]);
	--self->count;
	memmove(&self->list[index], &self->list[index + 1], (self->count - index) * sizeof *self->list);
	memset(&self->list[self->count], 0, sizeof *self->list);
	find_period(self);
	return D3D_OK;
}

/* ---- the block of a compressed set ---- */

/* A mark, how many animations, and of each its name, padded to four bytes, then for each part how many keys and the keys: a time and three
 * or four values. Keys that those beside them give as well are left out. The block of Microsoft's library is another, and not described. */
enum { BLOCK_MARK = 0x4e415652 };

typedef struct {
	BYTE *data;
	size_t size, room;
	BOOL failed;
} block;

static void put(block *to, const void *from, size_t size)
{
	const size_t whole = (size + 3) & ~(size_t)3;
	if (to->room - to->size < whole) {
		const size_t wanted = MAX(to->room * 2, to->size + whole + 256);
		BYTE *const more = grow(to->data, wanted);
		if (!more) {
			to->failed = TRUE;
			return;
		}
		to->data = more;
		to->room = wanted;
	}
	memset(to->data + to->size, 0, whole);
	memcpy(to->data + to->size, from, size);
	to->size += whole;
}

/* Whether all keys between two lie, but for `error`, where the two alone would put them. */
static BOOL spare(const moments *list, UINT from, UINT to, BOOL turns, float error)
{
	moment ends[] = {list->keys[from], list->keys[to]};
	const moments alone = {2, ends};
	for (UINT key = from + 1; key < to; ++key) {
		float value[4];
		value_at(&alone, list->keys[key].time, turns, value);
		for (UINT index = 0; index < 4; ++index)
			if (fabs(value[index] - list->keys[key].value[index]) > error)
				return FALSE;
	}
	return TRUE;
}

static void put_keys(block *to, const moments *list, UINT part, float error)
{
	const size_t counted = to->size;
	const UINT values = part == ROTATION ? 4 : 3;
	DWORD kept = 0;
	put(to, &kept, sizeof kept);
	for (UINT key = 0; key < list->count; ++kept) {
		UINT next = key + 1;
		put(to, &list->keys[key], (values + 1) * sizeof(float));
		while (next + 1 < list->count && next - key < 64 && spare(list, key, next + 1, part == ROTATION, error))
			++next;
		key = next;
	}
	if (!to->failed)
		memcpy(to->data + counted, &kept, sizeof kept);
}

static HRESULT STDMETHODCALLTYPE set_Compress(ID3DXKeyframedAnimationSet *iface, DWORD flags, float loss, D3DXFRAME *hierarchy, ID3DXBuffer **out)
{
	const animation_set *const self = SELF(iface);
	const DWORD start[] = {BLOCK_MARK, self->count};
	block made = {0};
	if (!out || loss < 0 || loss > 1)
		return D3DERR_INVALIDCALL;
	put(&made, start, sizeof start);
	for (UINT index = 0; index < self->count; ++index) {
		put(&made, self->list[index].name, strlen(self->list[index].name) + 1);
		for (UINT part = 0; part < PARTS; ++part)
			put_keys(&made, &self->list[index].parts[part], part, 1e-5f + loss * 0.1f);
	}
	const HRESULT result = made.failed ? E_OUTOFMEMORY : D3DXCreateBuffer((DWORD)made.size, out);
	if (SUCCEEDED(result))
		memcpy(ID3DXBuffer_GetBufferPointer(*out), made.data, made.size);
	FREE(made.data);
	return result;
}

static HRESULT read_block(animation_set *own)
{
	const BYTE *const data = ID3DXBuffer_GetBufferPointer(own->data);
	const size_t size = ID3DXBuffer_GetBufferSize(own->data);
	const DWORD *const start = (const DWORD *)data;
	size_t at = 2 * sizeof(DWORD);
	/* An animation takes at least its name and three counts. */
	if (size < at || start[0] != BLOCK_MARK || start[1] > (size - at) / 16)
		return D3DXERR_INVALIDDATA;
	own->room = start[1];
	if (!(own->list = ALLOC(MAX(own->room, 1) * sizeof *own->list)))
		return E_OUTOFMEMORY;
	for (; own->count < own->room; ++own->count) {
		animation *const one = &own->list[own->count];
		const char *const name = (const char *)data + at;
		const BYTE *const end = at < size ? memchr(name, 0, size - at) : NULL;
		if (!end || !(one->name = copy_text(name)))
			return D3DXERR_INVALIDDATA;
		at = ((size_t)(end - data) + 4) & ~(size_t)3;
		for (UINT part = 0; part < PARTS; ++part) {
			const UINT values = part == ROTATION ? 4 : 3;
			DWORD count;
			if (at + sizeof count > size)
				return D3DXERR_INVALIDDATA;
			memcpy(&count, data + at, sizeof count);
			at += sizeof count;
			if (count > (size - at) / ((values + 1) * sizeof(float)))
				return D3DXERR_INVALIDDATA;
			if (!take_keys(&one->parts[part], data + at, count, values))
				return E_OUTOFMEMORY;
			at += count * (values + 1) * sizeof(float);
		}
	}
	return D3D_OK;
}

static HRESULT STDMETHODCALLTYPE set_GetCompressedData(ID3DXCompressedAnimationSet *iface, ID3DXBuffer **out)
{
	if (!out)
		return D3DERR_INVALIDCALL;
	*out = SELF(iface)->data;
	ID3DXBuffer_AddRef(*out);
	return D3D_OK;
}

static ID3DXKeyframedAnimationSetVtbl keyframed_methods = {
	set_QueryInterface, set_AddRef, set_Release, set_GetName, set_GetPeriod, set_GetPeriodicPosition, set_GetNumAnimations, set_GetAnimationNameByIndex,
	set_GetAnimationIndexByName, set_GetSRT, set_GetCallback, set_GetPlaybackType, set_GetSourceTicksPerSecond, set_GetNumScaleKeys, set_GetScaleKeys,
	set_GetScaleKey, set_SetScaleKey, set_GetNumRotationKeys, set_GetRotationKeys, set_GetRotationKey, set_SetRotationKey, set_GetNumTranslationKeys,
	set_GetTranslationKeys, set_GetTranslationKey, set_SetTranslationKey, set_GetNumCallbackKeys, set_GetCallbackKeys, set_GetCallbackKey,
	set_SetCallbackKey, set_UnregisterScaleKey, set_UnregisterRotationKey, set_UnregisterTranslationKey, set_RegisterAnimationSRTKeys, set_Compress,
	set_UnregisterAnimation,
};

#define SAME(name) (void *)set_##name

static ID3DXCompressedAnimationSetVtbl compressed_methods = {
	SAME(QueryInterface), SAME(AddRef), SAME(Release), SAME(GetName), SAME(GetPeriod), SAME(GetPeriodicPosition), SAME(GetNumAnimations),
	SAME(GetAnimationNameByIndex), SAME(GetAnimationIndexByName), SAME(GetSRT), SAME(GetCallback), SAME(GetPlaybackType), SAME(GetSourceTicksPerSecond),
	set_GetCompressedData, SAME(GetNumCallbackKeys), SAME(GetCallbackKeys),
};

static animation_set *make_set(const char *name, double ticks, D3DXPLAYBACK_TYPE playback, UINT room, UINT calls, const D3DXKEY_CALLBACK *list)
{
	animation_set *const made = ALLOC(sizeof *made);
	if (!made)
		return NULL;
	made->references = 1;
	made->name = copy_text(name);
	made->ticks = ticks;
	made->playback = playback;
	made->room = room;
	made->call_count = calls;
	made->calls = copy_block(list, calls * sizeof *list);
	made->list = room ? ALLOC(room * sizeof *made->list) : NULL;
	if ((name && !made->name) || !made->calls || (room && !made->list)) {
		FREE(made->name);
		FREE(made->calls);
		FREE(made->list);
		FREE(made);
		return NULL;
	}
	return made;
}

HRESULT WINAPI D3DXCreateKeyframedAnimationSet(const char *name, double ticks, D3DXPLAYBACK_TYPE playback, UINT animations, UINT calls,
	const D3DXKEY_CALLBACK *list, ID3DXKeyframedAnimationSet **out)
{
	if (!out || !animations || ticks <= 0 || playback > D3DXPLAY_PINGPONG || (calls && !list))
		return D3DERR_INVALIDCALL;
	animation_set *const made = make_set(name, ticks, playback, animations, calls, list);
	if (!made)
		return E_OUTOFMEMORY;
	made->keyframed.lpVtbl = &keyframed_methods;
	find_period(made);
	*out = &made->keyframed;
	return D3D_OK;
}

HRESULT WINAPI D3DXCreateCompressedAnimationSet(const char *name, double ticks, D3DXPLAYBACK_TYPE playback, ID3DXBuffer *data, UINT calls,
	const D3DXKEY_CALLBACK *list, ID3DXCompressedAnimationSet **out)
{
	if (!out || !data || ticks <= 0 || playback > D3DXPLAY_PINGPONG || (calls && !list))
		return D3DERR_INVALIDCALL;
	animation_set *const made = make_set(name, ticks, playback, 0, calls, list);
	if (!made)
		return E_OUTOFMEMORY;
	made->compressed.lpVtbl = &compressed_methods;
	made->data = data;
	ID3DXBuffer_AddRef(data);
	const HRESULT result = read_block(made);
	if (FAILED(result)) {
		/* The half-read animation past the count goes too. */
		made->count = MIN(made->count + 1, made->room);
		set_Release(&made->keyframed);
		return result;
	}
	find_period(made);
	*out = &made->compressed;
	return D3D_OK;
}
