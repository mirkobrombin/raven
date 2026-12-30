/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* ICodecAPI of the encoders: how they weigh size, quality and time. */
#include "mfencoder.h"

typedef struct {
	GUID id;
	VARTYPE type;
	UINT32 usual, least, most;
} rule;

/* In the order of the settings. The rate control and the names of its kinds are those of codecapi.h. */
static const rule rules[SETTINGS] = {
	{{0x1c0608e9, 0x370c, 0x4710, {0x8a, 0x58, 0xcb, 0x61, 0x81, 0xc4, 0x24, 0x23}}, VT_UI4, 2, 0, 3},
	{{0xfcbf57a3, 0x7ea5, 0x4b0c, {0x96, 0x44, 0x69, 0xb4, 0x0c, 0x39, 0xc3, 0x91}}, VT_UI4, 70, 0, 100},
	{{0x98332df8, 0x03cd, 0x476b, {0x89, 0xfa, 0x3f, 0x9e, 0x44, 0x2d, 0xec, 0x9f}}, VT_UI4, 33, 0, 100},
	{{0xf7222374, 0x2144, 0x4815, {0xb5, 0x50, 0xa3, 0x7f, 0x8e, 0x12, 0xee, 0x52}}, VT_UI4, 0, 1, 0xffffffff},
	{{0x9651eae4, 0x39b9, 0x4ebf, {0x85, 0xef, 0xd7, 0xf4, 0x44, 0xec, 0x74, 0x65}}, VT_UI4, 0, 1, 0xffffffff},
	{{0x95f31b26, 0x95a4, 0x41aa, {0x93, 0x03, 0x24, 0x6a, 0x7f, 0xc6, 0xee, 0xf1}}, VT_UI4, 0, 0, 0x7fffffff},
	{{0x8d390aac, 0xdc5c, 0x4200, {0xb5, 0x7f, 0x81, 0x4d, 0x04, 0xba, 0xba, 0xb2}}, VT_UI4, 0, 0, 2},
	{{0x9c27891a, 0xed7a, 0x40e1, {0x88, 0xe8, 0xb2, 0x27, 0x27, 0xa0, 0x24, 0xee}}, VT_BOOL, 0, 0, 1},
};

static encoder *owner(ICodecAPI *face) { return CONTAINING_RECORD(face, encoder, codec); }

static setting find(const GUID *id)
{
	setting which = 0;
	while (id && which < SETTINGS && !IsEqualGUID(&rules[which].id, id))
		++which;
	return id ? which : SETTINGS;
}

static void answer(VARIANT *out, setting which, UINT32 value)
{
	ZeroMemory(out, sizeof *out);
	V_VT(out) = rules[which].type;
	if (rules[which].type == VT_BOOL)
		V_BOOL(out) = value ? VARIANT_TRUE : VARIANT_FALSE;
	else
		V_UI4(out) = value;
}

void default_settings(encoder *self)
{
	for (setting which = 0; which < SETTINGS; ++which)
		self->settings[which] = rules[which].usual;
	forget_header(self);
}

static HRESULT WINAPI codec_query(ICodecAPI *face, REFIID iid, void **out) { return IMFTransform_QueryInterface(&owner(face)->transform, iid, out); }
static ULONG WINAPI codec_reference(ICodecAPI *face) { return IMFTransform_AddRef(&owner(face)->transform); }
static ULONG WINAPI codec_release(ICodecAPI *face) { return IMFTransform_Release(&owner(face)->transform); }

static HRESULT WINAPI codec_supported(ICodecAPI *face, const GUID *id) { return find(id) < SETTINGS ? S_OK : E_NOTIMPL; }

/* A stream keeps the settings it began with. */
static HRESULT WINAPI codec_modifiable(ICodecAPI *face, const GUID *id)
{
	return find(id) == SETTINGS ? E_NOTIMPL : owner(face)->media ? S_FALSE : S_OK;
}

static HRESULT WINAPI codec_range(ICodecAPI *face, const GUID *id, VARIANT *least, VARIANT *most, VARIANT *step)
{
	const setting which = find(id);
	if (!least || !most || !step)
		return E_POINTER;
	if (which == SETTINGS)
		return E_NOTIMPL;
	answer(least, which, rules[which].least);
	answer(most, which, rules[which].most);
	answer(step, which, 1);
	return S_OK;
}

/* The kinds of rate control are a list, everything else has a range. */
static HRESULT WINAPI codec_values(ICodecAPI *face, const GUID *id, VARIANT **values, ULONG *count)
{
	if (!values || !count)
		return E_POINTER;
	*values = NULL;
	*count = 0;
	if (find(id) != RATE_CONTROL)
		return E_NOTIMPL;
	if (!(*values = CoTaskMemAlloc((rules[RATE_CONTROL].most + 1) * sizeof **values)))
		return E_OUTOFMEMORY;
	while (*count <= rules[RATE_CONTROL].most) {
		answer(*values + *count, RATE_CONTROL, *count);
		++*count;
	}
	return S_OK;
}

static HRESULT WINAPI codec_default(ICodecAPI *face, const GUID *id, VARIANT *value)
{
	const setting which = find(id);
	if (!value)
		return E_POINTER;
	if (which == SETTINGS)
		return E_NOTIMPL;
	answer(value, which, rules[which].usual);
	return S_OK;
}

static HRESULT WINAPI codec_get(ICodecAPI *face, const GUID *id, VARIANT *value)
{
	encoder *const self = owner(face);
	const setting which = find(id);
	UINT32 now;
	if (!value)
		return E_POINTER;
	if (which == SETTINGS)
		return E_NOTIMPL;
	EnterCriticalSection(&self->lock);
	now = self->settings[which];
	/* The bitrate of the type counts until another one is set. */
	if (which == MEAN_RATE && !now)
		now = self->track.kept.bits_per_second;
	LeaveCriticalSection(&self->lock);
	answer(value, which, now);
	return S_OK;
}

static HRESULT WINAPI codec_set(ICodecAPI *face, const GUID *id, VARIANT *value)
{
	encoder *const self = owner(face);
	const setting which = find(id);
	HRESULT status = S_OK;
	UINT32 wanted;
	if (!value)
		return E_POINTER;
	if (which == SETTINGS)
		return E_NOTIMPL;
	if (V_VT(value) == VT_BOOL)
		wanted = V_BOOL(value) != VARIANT_FALSE;
	else if (V_VT(value) == VT_UI4)
		wanted = V_UI4(value);
	else
		return E_INVALIDARG;
	if (wanted < rules[which].least || wanted > rules[which].most)
		return E_INVALIDARG;
	EnterCriticalSection(&self->lock);
	if (self->media)
		status = E_FAIL;
	else {
		self->settings[which] = wanted;
		forget_header(self);
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI codec_follow(ICodecAPI *face, const GUID *id, LONG_PTR data) { return E_NOTIMPL; }
static HRESULT WINAPI codec_unfollow(ICodecAPI *face, const GUID *id) { return E_NOTIMPL; }

static HRESULT WINAPI codec_defaults(ICodecAPI *face)
{
	encoder *const self = owner(face);
	HRESULT status = S_OK;
	EnterCriticalSection(&self->lock);
	if (self->media)
		status = E_FAIL;
	else
		default_settings(self);
	LeaveCriticalSection(&self->lock);
	return status;
}

/* No setting changes another one. */
static HRESULT WINAPI codec_set_telling(ICodecAPI *face, const GUID *id, VARIANT *value, GUID **changed, ULONG *count)
{
	if (!changed || !count)
		return E_POINTER;
	*changed = NULL;
	*count = 0;
	return codec_set(face, id, value);
}

static HRESULT WINAPI codec_defaults_telling(ICodecAPI *face, GUID **changed, ULONG *count) { return E_NOTIMPL; }
static HRESULT WINAPI codec_store(ICodecAPI *face, IStream *stream) { return E_NOTIMPL; }
static HRESULT WINAPI codec_load(ICodecAPI *face, IStream *stream) { return E_NOTIMPL; }
static HRESULT WINAPI codec_load_telling(ICodecAPI *face, IStream *stream, GUID **changed, ULONG *count) { return E_NOTIMPL; }

ICodecAPIVtbl codec_table = {codec_query, codec_reference, codec_release, codec_supported, codec_modifiable, codec_range, codec_values,
	codec_default, codec_get, codec_set, codec_follow, codec_unfollow, codec_defaults, codec_set_telling, codec_defaults_telling, codec_store,
	codec_load, codec_load_telling};
