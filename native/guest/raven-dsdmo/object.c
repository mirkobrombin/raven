/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven sound effects component: dsdmo.dll, the media objects of DirectSound's effects.
 *
 * One object serves all of them: a table gives each its class, the interface of its parameters and what those are, and effects.c what it
 * does to the sounds. */
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <mmreg.h>
#include <ocidl.h>
#include <mediaobj.h>
#include <mediaerr.h>
#include <uuids.h>
#include <dsound.h>
#include <string.h>
#include "effects.h"

/* The interfaces of medparam.h, whose methods the header of the compiler has in another order. */
DEFINE_GUID(parameters_face, 0x6d6cbb61, 0xa223, 0x44aa, 0x84, 0x2f, 0xa2, 0xf0, 0x67, 0x50, 0xbe, 0x6e);
DEFINE_GUID(parameter_info_face, 0x6d6cbb60, 0xa223, 0x44aa, 0x84, 0x2f, 0xa2, 0xf0, 0x67, 0x50, 0xbe, 0x6d);
DEFINE_GUID(reference_time, 0x93ad712b, 0xdaa0, 0x4ffe, 0xbc, 0x81, 0xb0, 0xce, 0x50, 0x0f, 0xcd, 0xd9);

enum parameter_type { WHOLE, REAL, SWITCH, CHOICE };

typedef struct {
	int type;
	DWORD caps;
	float least, most, usual;
	WCHAR unit[32], label[32];
} parameter_info;

typedef struct {
	enum parameter_type type;
	/* Where the structure of the effect keeps it. */
	BYTE place;
	float least, most, usual;
	const WCHAR *unit, *label;
} parameter;

typedef struct {
	const GUID *class_id, *face;
	DWORD count;
	parameter parameters[EFFECT_VALUES];
} description;

static const description descriptions[EFFECT_KINDS] = {
	[EFFECT_GARGLE] = {&GUID_DSFX_STANDARD_GARGLE, &IID_IDirectSoundFXGargle, 2, {
		{WHOLE, 0, 1, 1000, 20, L"Hz", L"Rate"},
		{CHOICE, 1, 0, 1, 0, L"", L"WaveShape"}}},
	[EFFECT_CHORUS] = {&GUID_DSFX_STANDARD_CHORUS, &IID_IDirectSoundFXChorus, 7, {
		{REAL, 0, 0, 100, 50, L"%", L"WetDryMix"},
		{REAL, 1, 0, 100, 10, L"", L"Depth"},
		{REAL, 3, 0, 10, 1.1f, L"Hz", L"Frequency"},
		{CHOICE, 4, 0, 1, 1, L"", L"WaveShape"},
		{WHOLE, 6, 0, 4, 3, L"", L"Phase"},
		{REAL, 2, -99, 99, 25, L"", L"Feedback"},
		{REAL, 5, 0, 20, 16, L"", L"Delay"}}},
	[EFFECT_FLANGER] = {&GUID_DSFX_STANDARD_FLANGER, &IID_IDirectSoundFXFlanger, 7, {
		{REAL, 0, 0, 100, 50, L"%", L"WetDryMix"},
		{CHOICE, 4, 0, 1, 1, L"", L"WaveShape"},
		{REAL, 3, 0, 10, .25f, L"Hz", L"Frequency"},
		{REAL, 1, 0, 100, 100, L"", L"Depth"},
		{WHOLE, 6, 0, 4, 2, L"", L"Phase"},
		{REAL, 2, -99, 99, -50, L"", L"Feedback"},
		{REAL, 5, 0, 4, 2, L"", L"Delay"}}},
	[EFFECT_ECHO] = {&GUID_DSFX_STANDARD_ECHO, &IID_IDirectSoundFXEcho, 5, {
		{REAL, 0, 0, 100, 50, L"", L"WetDryMix"},
		{REAL, 1, 0, 100, 50, L"", L"Feedback"},
		{REAL, 2, 1, 2000, 500, L"", L"LeftDelay"},
		{REAL, 3, 1, 2000, 500, L"", L"RightDelay"},
		{SWITCH, 4, 0, 1, 0, L"", L"PanDelay"}}},
	[EFFECT_DISTORTION] = {&GUID_DSFX_STANDARD_DISTORTION, &IID_IDirectSoundFXDistortion, 5, {
		{REAL, 0, -60, 0, -18, L"", L"Gain"},
		{REAL, 1, 0, 100, 15, L"", L"Edge"},
		{REAL, 4, 100, 8000, 8000, L"", L"PreLowpassCutoff"},
		{REAL, 2, 100, 8000, 2400, L"", L"PostEQCenterFrequency"},
		{REAL, 3, 100, 8000, 2400, L"", L"PostEQBandwidth"}}},
	[EFFECT_COMPRESSOR] = {&GUID_DSFX_STANDARD_COMPRESSOR, &IID_IDirectSoundFXCompressor, 6, {
		{REAL, 0, -60, 60, 0, L"", L"Gain"},
		{REAL, 1, .01f, 500, 10, L"", L"Attack"},
		{REAL, 2, 50, 3000, 200, L"", L"Release"},
		{REAL, 3, -60, 0, -20, L"", L"Threshold"},
		{REAL, 4, 1, 100, 3, L"", L"Ratio"},
		{REAL, 5, 0, 4, 4, L"", L"Predelay"}}},
	[EFFECT_EQUALIZER] = {&GUID_DSFX_STANDARD_PARAMEQ, &IID_IDirectSoundFXParamEq, 3, {
		{REAL, 0, 80, 16000, 8000, L"", L"Center"},
		{REAL, 1, 1, 36, 12, L"", L"Bandwidth"},
		{REAL, 2, -15, 15, 0, L"", L"Gain"}}},
	[EFFECT_ROOM] = {&GUID_DSFX_STANDARD_I3DL2REVERB, &IID_IDirectSoundFXI3DL2Reverb, 12, {
		{WHOLE, 0, -10000, 0, -1000, L"mB", L"Room"},
		{WHOLE, 1, -10000, 0, -100, L"mB", L"RoomHF"},
		{REAL, 2, 0, 10, 0, L"", L"RoomRolloffFactor"},
		{REAL, 3, .1f, 20, 1.49f, L"s", L"DecayTime"},
		{REAL, 4, .1f, 2, .83f, L"", L"DecayHFRatio"},
		{WHOLE, 5, -10000, 1000, -2602, L"mB", L"Reflections"},
		{REAL, 6, 0, .3f, .007f, L"s", L"ReflectionsDelay"},
		{WHOLE, 7, -10000, 2000, 200, L"mB", L"Reverb"},
		{REAL, 8, 0, .1f, .011f, L"s", L"ReverbDelay"},
		{REAL, 9, 0, 100, 100, L"%", L"Diffusion"},
		{REAL, 10, 0, 100, 100, L"%", L"Density"},
		{REAL, 11, 20, 20000, 5000, L"Hz", L"HFReference"}}},
	[EFFECT_WAVES] = {&GUID_DSFX_WAVES_REVERB, &IID_IDirectSoundFXWavesReverb, 4, {
		{REAL, 0, -96, 0, 0, L"dB", L"InGain"},
		{REAL, 1, -96, 0, 0, L"dB", L"ReverbMix"},
		{REAL, 2, .001f, 3000, 1000, L"ms", L"ReverbTime"},
		{REAL, 3, .001f, .999f, .001f, L"", L"HighFreqRTRatio"}}},
};

/* The faces of the object, each a pointer to its methods. */
enum { ITSELF, WHOLE_OBJECT, IN_PLACE, VALUES, INFO, SETTINGS, KEPT, PAGES, FACES };

typedef struct {
	const void *faces[FACES];
	LONG references;
	IUnknown *outer;
	const description *about;
	CRITICAL_SECTION lock;
	/* What the program set, in the structure of the effect, and the room and quality of the one that has them. */
	union { LONG whole; float real; } values[EFFECT_VALUES];
	DWORD preset;
	LONG quality;
	BOOL set[2], ready;
	WAVEFORMATEX formats[2];
	IMediaBuffer *given;
	DWORD read, given_flags;
	REFERENCE_TIME time, length;
	effect sound;
} object;

static volatile LONG objects;

static object *object_at(void *self, int face) { return (object *)((const void **)self - face); }

/* ---- the object itself, and the program's own around it ---- */

static HRESULT WINAPI itself_query(void *self, REFIID iid, void **out)
{
	object *const mine = object_at(self, ITSELF);
	static const struct {
		const GUID *id;
		int face;
	} known[] = {{&IID_IUnknown, ITSELF}, {&IID_IMediaObject, WHOLE_OBJECT}, {&IID_IMediaObjectInPlace, IN_PLACE}, {&parameters_face, VALUES},
		{&parameter_info_face, INFO}, {&IID_IPersist, KEPT}, {&IID_IPersistStream, KEPT}, {&IID_ISpecifyPropertyPages, PAGES}};
	if (!out)
		return E_POINTER;
	*out = NULL;
	for (DWORD each = 0; each < ARRAYSIZE(known); ++each)
		if (IsEqualGUID(iid, known[each].id))
			*out = &mine->faces[known[each].face];
	if (IsEqualGUID(iid, mine->about->face))
		*out = &mine->faces[SETTINGS];
	if (!*out)
		return E_NOINTERFACE;
	IUnknown_AddRef((IUnknown *)*out);
	return S_OK;
}
static ULONG WINAPI itself_reference(void *self) { return InterlockedIncrement(&object_at(self, ITSELF)->references); }

static void drop_buffer(object *self)
{
	if (self->given)
		IMediaBuffer_Release(self->given);
	self->given = NULL;
	self->read = 0;
}

static ULONG WINAPI itself_release(void *self)
{
	object *const mine = object_at(self, ITSELF);
	const ULONG left = InterlockedDecrement(&mine->references);
	if (!left) {
		drop_buffer(mine);
		effect_stop(&mine->sound);
		DeleteCriticalSection(&mine->lock);
		HeapFree(GetProcessHeap(), 0, mine);
		InterlockedDecrement(&objects);
	}
	return left;
}

#define THROUGH_OUTER(name, face) \
	static HRESULT WINAPI name##_query(void *self, REFIID iid, void **out) { return IUnknown_QueryInterface(object_at(self, face)->outer, iid, out); } \
	static ULONG WINAPI name##_reference(void *self) { return IUnknown_AddRef(object_at(self, face)->outer); } \
	static ULONG WINAPI name##_release(void *self) { return IUnknown_Release(object_at(self, face)->outer); }

THROUGH_OUTER(object, WHOLE_OBJECT)
THROUGH_OUTER(place, IN_PLACE)
THROUGH_OUTER(values, VALUES)
THROUGH_OUTER(info, INFO)
THROUGH_OUTER(settings, SETTINGS)
THROUGH_OUTER(kept, KEPT)
THROUGH_OUTER(pages, PAGES)

/* ---- parameters ---- */

static float value_of(const object *self, const parameter *each)
{
	return each->type == REAL ? self->values[each->place].real : (float)self->values[each->place].whole;
}

static BOOL value_allowed(const parameter *each, float value) { return value >= each->least && value <= each->most; }

static void apply(object *self)
{
	for (DWORD each = 0; each < self->about->count; ++each)
		self->sound.values[self->about->parameters[each].place] = value_of(self, &self->about->parameters[each]);
	if (self->ready)
		effect_apply(&self->sound);
}

static HRESULT WINAPI settings_set(void *self, const void *values)
{
	object *const mine = object_at(self, SETTINGS);
	if (!values)
		return E_POINTER;
	EnterCriticalSection(&mine->lock);
	object asked = {.about = mine->about};
	memcpy(asked.values, values, mine->about->count * 4);
	HRESULT status = S_OK;
	for (DWORD each = 0; each < mine->about->count; ++each)
		if (!value_allowed(&mine->about->parameters[each], value_of(&asked, &mine->about->parameters[each])))
			status = E_INVALIDARG;
	if (status == S_OK) {
		memcpy(mine->values, asked.values, sizeof mine->values);
		apply(mine);
	}
	LeaveCriticalSection(&mine->lock);
	return status;
}

static HRESULT WINAPI settings_get(void *self, void *values)
{
	object *const mine = object_at(self, SETTINGS);
	if (!values)
		return E_POINTER;
	EnterCriticalSection(&mine->lock);
	memcpy(values, mine->values, mine->about->count * 4);
	LeaveCriticalSection(&mine->lock);
	return S_OK;
}

/* The rooms of the I3DL2 specification, in the order of dsound.h, which starts with the one the object has. */
static const DSFXI3DL2Reverb rooms[] = {
	{I3DL2_ENVIRONMENT_PRESET_DEFAULT},
	{I3DL2_ENVIRONMENT_PRESET_GENERIC},
	{I3DL2_ENVIRONMENT_PRESET_PADDEDCELL},
	{I3DL2_ENVIRONMENT_PRESET_ROOM},
	{I3DL2_ENVIRONMENT_PRESET_BATHROOM},
	{I3DL2_ENVIRONMENT_PRESET_LIVINGROOM},
	{I3DL2_ENVIRONMENT_PRESET_STONEROOM},
	{I3DL2_ENVIRONMENT_PRESET_AUDITORIUM},
	{I3DL2_ENVIRONMENT_PRESET_CONCERTHALL},
	{I3DL2_ENVIRONMENT_PRESET_CAVE},
	{I3DL2_ENVIRONMENT_PRESET_ARENA},
	{I3DL2_ENVIRONMENT_PRESET_HANGAR},
	{I3DL2_ENVIRONMENT_PRESET_CARPETEDHALLWAY},
	{I3DL2_ENVIRONMENT_PRESET_HALLWAY},
	{I3DL2_ENVIRONMENT_PRESET_STONECORRIDOR},
	{I3DL2_ENVIRONMENT_PRESET_ALLEY},
	{I3DL2_ENVIRONMENT_PRESET_FOREST},
	{I3DL2_ENVIRONMENT_PRESET_CITY},
	{I3DL2_ENVIRONMENT_PRESET_MOUNTAINS},
	{I3DL2_ENVIRONMENT_PRESET_QUARRY},
	{I3DL2_ENVIRONMENT_PRESET_PLAIN},
	{I3DL2_ENVIRONMENT_PRESET_PARKINGLOT},
	{I3DL2_ENVIRONMENT_PRESET_SEWERPIPE},
	{I3DL2_ENVIRONMENT_PRESET_UNDERWATER},
	{I3DL2_ENVIRONMENT_PRESET_SMALLROOM},
	{I3DL2_ENVIRONMENT_PRESET_MEDIUMROOM},
	{I3DL2_ENVIRONMENT_PRESET_LARGEROOM},
	{I3DL2_ENVIRONMENT_PRESET_MEDIUMHALL},
	{I3DL2_ENVIRONMENT_PRESET_LARGEHALL},
	{I3DL2_ENVIRONMENT_PRESET_PLATE},
};

static HRESULT WINAPI settings_set_preset(void *self, DWORD preset)
{
	if (preset >= ARRAYSIZE(rooms))
		return E_INVALIDARG;
	const HRESULT status = settings_set(self, &rooms[preset]);
	if (status == S_OK)
		object_at(self, SETTINGS)->preset = preset;
	return status;
}
static HRESULT WINAPI settings_get_preset(void *self, DWORD *preset)
{
	return preset ? (*preset = object_at(self, SETTINGS)->preset, S_OK) : E_POINTER;
}
static HRESULT WINAPI settings_set_quality(void *self, LONG quality)
{
	if (quality < DSFX_I3DL2REVERB_QUALITY_MIN || quality > DSFX_I3DL2REVERB_QUALITY_MAX)
		return E_INVALIDARG;
	object_at(self, SETTINGS)->quality = quality;
	return S_OK;
}
static HRESULT WINAPI settings_get_quality(void *self, LONG *quality)
{
	return quality ? (*quality = object_at(self, SETTINGS)->quality, S_OK) : E_POINTER;
}
static const void *const settings_table[] = {settings_query, settings_reference, settings_release, settings_set, settings_get,
	settings_set_preset, settings_get_preset, settings_set_quality, settings_get_quality};

static HRESULT WINAPI values_get(void *self, DWORD index, float *value)
{
	object *const mine = object_at(self, VALUES);
	if (index >= mine->about->count)
		return E_INVALIDARG;
	if (!value)
		return E_POINTER;
	EnterCriticalSection(&mine->lock);
	*value = value_of(mine, &mine->about->parameters[index]);
	LeaveCriticalSection(&mine->lock);
	return S_OK;
}
static HRESULT WINAPI values_set(void *self, DWORD index, float value)
{
	object *const mine = object_at(self, VALUES);
	if (index >= mine->about->count)
		return E_INVALIDARG;
	const parameter *const each = &mine->about->parameters[index];
	if (!value_allowed(each, value))
		return E_INVALIDARG;
	EnterCriticalSection(&mine->lock);
	if (each->type == REAL)
		mine->values[each->place].real = value;
	else
		mine->values[each->place].whole = (LONG)value;
	apply(mine);
	LeaveCriticalSection(&mine->lock);
	return S_OK;
}
/* Values that move by themselves are not provided. */
static HRESULT WINAPI values_envelope(void *self, DWORD index, DWORD count, void *segments) { return (void)self, (void)index, (void)count, (void)segments, E_NOTIMPL; }
static HRESULT WINAPI values_flush(void *self, DWORD index, REFERENCE_TIME from, REFERENCE_TIME to)
{
	return (void)from, (void)to, index >= object_at(self, VALUES)->about->count && index != ~0u ? E_INVALIDARG : S_OK;
}
static HRESULT WINAPI values_time(void *self, GUID format, DWORD data) { return (void)self, (void)data, IsEqualGUID(&format, &reference_time) ? S_OK : E_INVALIDARG; }
static const void *const values_table[] = {values_query, values_reference, values_release, values_get, values_set, values_envelope, values_flush, values_time};

static HRESULT WINAPI info_count(void *self, DWORD *count) { return count ? (*count = object_at(self, INFO)->about->count, S_OK) : E_POINTER; }
static HRESULT WINAPI info_about(void *self, DWORD index, parameter_info *out)
{
	const description *const about = object_at(self, INFO)->about;
	if (index >= about->count)
		return E_INVALIDARG;
	if (!out)
		return E_POINTER;
	const parameter *const each = &about->parameters[index];
	memset(out, 0, sizeof *out);
	out->type = each->type;
	/* It may jump and follow every curve. */
	out->caps = 0x1f;
	out->least = each->least;
	out->most = each->most;
	out->usual = each->usual;
	lstrcpynW(out->unit, each->unit, ARRAYSIZE(out->unit));
	lstrcpynW(out->label, each->label, ARRAYSIZE(out->label));
	return S_OK;
}
/* The label and the unit, each with its end, and the end of the list. */
static HRESULT WINAPI info_text(void *self, DWORD index, WCHAR **text)
{
	const description *const about = object_at(self, INFO)->about;
	if (index >= about->count)
		return E_INVALIDARG;
	if (!text)
		return E_POINTER;
	const parameter *const each = &about->parameters[index];
	const int label = lstrlenW(each->label) + 1, unit = lstrlenW(each->unit) + 1;
	WCHAR *const made = CoTaskMemAlloc((label + unit + 1) * sizeof(WCHAR));
	if (!made)
		return E_OUTOFMEMORY;
	memcpy(made, each->label, label * sizeof(WCHAR));
	memcpy(made + label, each->unit, unit * sizeof(WCHAR));
	made[label + unit] = 0;
	*text = made;
	return S_OK;
}
static HRESULT WINAPI info_time_count(void *self, DWORD *count) { return (void)self, count ? (*count = 1, S_OK) : E_POINTER; }
static HRESULT WINAPI info_time(void *self, DWORD index, GUID *format)
{
	(void)self;
	return !format ? E_POINTER : index ? E_INVALIDARG : (*format = reference_time, S_OK);
}
static HRESULT WINAPI info_time_now(void *self, GUID *format, DWORD *data)
{
	(void)self;
	if (!format || !data)
		return E_POINTER;
	*format = reference_time;
	*data = 0;
	return S_OK;
}
static const void *const info_table[] = {info_query, info_reference, info_release, info_count, info_about, info_text, info_time_count, info_time, info_time_now};

/* ---- the streams and their types ---- */

static HRESULT WINAPI object_streams(void *self, DWORD *ins, DWORD *outs)
{
	(void)self;
	if (!ins || !outs)
		return E_POINTER;
	*ins = *outs = 1;
	return S_OK;
}
static HRESULT WINAPI object_stream_about(void *self, DWORD stream, DWORD *flags)
{
	(void)self;
	return stream ? DMO_E_INVALIDSTREAMINDEX : flags ? (*flags = 0, S_OK) : E_POINTER;
}

static HRESULT type_make(const WAVEFORMATEX *format, DMO_MEDIA_TYPE *out)
{
	BYTE *const kept = CoTaskMemAlloc(sizeof *format);
	if (!kept)
		return E_OUTOFMEMORY;
	memcpy(kept, format, sizeof *format);
	*out = (DMO_MEDIA_TYPE){MEDIATYPE_Audio, format->wFormatTag == WAVE_FORMAT_PCM ? MEDIASUBTYPE_PCM : MEDIASUBTYPE_IEEE_FLOAT, TRUE, FALSE,
		format->nBlockAlign, FORMAT_WaveFormatEx, NULL, sizeof *format, kept};
	return S_OK;
}

static HRESULT WINAPI object_type(void *self, DWORD stream, DWORD index, DMO_MEDIA_TYPE *out)
{
	static const WAVEFORMATEX usual = {WAVE_FORMAT_PCM, 2, 44100, 44100 * 4, 4, 16, 0};
	(void)self;
	if (stream)
		return DMO_E_INVALIDSTREAMINDEX;
	if (index)
		return DMO_E_NO_MORE_ITEMS;
	return out ? type_make(&usual, out) : S_OK;
}

static BOOL format_allowed(const object *self, const DMO_MEDIA_TYPE *type)
{
	const WAVEFORMATEX *const format = (const WAVEFORMATEX *)type->pbFormat;
	if (!IsEqualGUID(&type->majortype, &MEDIATYPE_Audio) || !IsEqualGUID(&type->formattype, &FORMAT_WaveFormatEx) ||
		(!IsEqualGUID(&type->subtype, &MEDIASUBTYPE_PCM) && !IsEqualGUID(&type->subtype, &MEDIASUBTYPE_IEEE_FLOAT)) ||
		type->cbFormat < sizeof(PCMWAVEFORMAT) || !format)
		return FALSE;
	const BOOL right_size = format->wFormatTag == WAVE_FORMAT_PCM ? format->wBitsPerSample == 8 || format->wBitsPerSample == 16 :
		format->wFormatTag == WAVE_FORMAT_IEEE_FLOAT && format->wBitsPerSample == 32;
	if (self->about == &descriptions[EFFECT_WAVES] && format->wBitsPerSample == 8)
		return FALSE;
	return right_size && (format->nChannels == 1 || format->nChannels == 2) && format->nSamplesPerSec >= 100 && format->nSamplesPerSec <= 200000 &&
		format->nBlockAlign == format->nChannels * format->wBitsPerSample / 8;
}

/* The frequencies of the distortion and of the equalizer stay below a third of the rate, and do not go back up with a higher rate. */
static void hold_frequencies(object *self, float highest)
{
	for (DWORD each = 0; each < self->about->count; ++each) {
		const parameter *const about = &self->about->parameters[each];
		const BOOL frequency = self->about == &descriptions[EFFECT_DISTORTION] ? about->place >= 2 : self->about == &descriptions[EFFECT_EQUALIZER] && !about->place;
		if (frequency && self->values[about->place].real > highest)
			self->values[about->place].real = highest;
	}
}

/* Both sides have one format: whichever is set last must be as the first. */
static HRESULT set_type(object *self, int side, DWORD stream, const DMO_MEDIA_TYPE *type, DWORD flags)
{
	if (stream)
		return DMO_E_INVALIDSTREAMINDEX;
	HRESULT status = S_OK;
	EnterCriticalSection(&self->lock);
	if (flags & DMO_SET_TYPEF_CLEAR) {
		self->set[side] = self->ready = FALSE;
	} else if (!type) {
		status = E_POINTER;
	} else if (!format_allowed(self, type) || (self->set[!side] && memcmp(type->pbFormat, &self->formats[!side], sizeof(PCMWAVEFORMAT)))) {
		status = DMO_E_TYPE_NOT_ACCEPTED;
	} else if (!(flags & DMO_SET_TYPEF_TEST_ONLY)) {
		memset(&self->formats[side], 0, sizeof self->formats[side]);
		memcpy(&self->formats[side], type->pbFormat, sizeof(PCMWAVEFORMAT));
		self->set[side] = TRUE;
		if (self->set[!side]) {
			self->ready = effect_start(&self->sound, self->formats[side].nSamplesPerSec, self->formats[side].nChannels);
			status = self->ready ? S_OK : E_OUTOFMEMORY;
			hold_frequencies(self, (float)(self->formats[side].nSamplesPerSec / 3));
		}
	}
	LeaveCriticalSection(&self->lock);
	return status;
}
static HRESULT WINAPI object_set_input(void *self, DWORD stream, const DMO_MEDIA_TYPE *type, DWORD flags) { return set_type(object_at(self, WHOLE_OBJECT), 0, stream, type, flags); }
static HRESULT WINAPI object_set_output(void *self, DWORD stream, const DMO_MEDIA_TYPE *type, DWORD flags) { return set_type(object_at(self, WHOLE_OBJECT), 1, stream, type, flags); }

static HRESULT current_type(object *self, int side, DWORD stream, DMO_MEDIA_TYPE *out)
{
	if (stream)
		return DMO_E_INVALIDSTREAMINDEX;
	if (!self->set[side])
		return DMO_E_TYPE_NOT_SET;
	return out ? type_make(&self->formats[side], out) : E_POINTER;
}
static HRESULT WINAPI object_input_now(void *self, DWORD stream, DMO_MEDIA_TYPE *out) { return current_type(object_at(self, WHOLE_OBJECT), 0, stream, out); }
static HRESULT WINAPI object_output_now(void *self, DWORD stream, DMO_MEDIA_TYPE *out) { return current_type(object_at(self, WHOLE_OBJECT), 1, stream, out); }

static HRESULT WINAPI object_input_size(void *self, DWORD stream, DWORD *size, DWORD *ahead, DWORD *alignment)
{
	const object *const mine = object_at(self, WHOLE_OBJECT);
	if (stream)
		return DMO_E_INVALIDSTREAMINDEX;
	if (!size || !ahead || !alignment)
		return E_POINTER;
	if (!mine->ready)
		return DMO_E_TYPE_NOT_SET;
	*size = mine->formats[0].nBlockAlign;
	*ahead = 0;
	*alignment = 1;
	return S_OK;
}
static HRESULT WINAPI object_output_size(void *self, DWORD stream, DWORD *size, DWORD *alignment)
{
	DWORD ahead;
	return object_input_size(self, stream, size, &ahead, alignment);
}
static HRESULT WINAPI object_latency(void *self, DWORD stream, REFERENCE_TIME *latency) { return (void)self, (void)latency, stream ? DMO_E_INVALIDSTREAMINDEX : E_NOTIMPL; }
static HRESULT WINAPI object_set_latency(void *self, DWORD stream, REFERENCE_TIME latency) { return (void)self, (void)latency, stream ? DMO_E_INVALIDSTREAMINDEX : E_NOTIMPL; }

/* ---- sounds ---- */

static LONG within(float sound, LONG least, LONG most) { return sound <= least ? least : sound >= most ? most : (LONG)sound; }

/* The object works on numbers from -32768 to 32767, whatever the program's are; what it answers is cut towards nought. */
static void run(object *self, BYTE *data, DWORD bytes)
{
	const WAVEFORMATEX *const format = &self->formats[0];
	DWORD left = bytes / format->nBlockAlign;
	if (format->wBitsPerSample == 32) {
		effect_run(&self->sound, (float *)data, left);
		return;
	}
	const BOOL small = format->wBitsPerSample == 8;
	while (left) {
		float sounds[512];
		const DWORD frames = left < 256 ? left : 256, count = frames * format->nChannels;
		SHORT *const wide = (SHORT *)data;
		for (DWORD each = 0; each < count; ++each)
			sounds[each] = small ? (data[each] - 128) * 256.f : wide[each];
		effect_run(&self->sound, sounds, frames);
		for (DWORD each = 0; each < count; ++each)
			if (small)
				data[each] = (BYTE)(128 + within(sounds[each] / 256, -128, 127));
			else
				wide[each] = (SHORT)within(sounds[each], -32768, 32767);
		data += frames * format->nBlockAlign;
		left -= frames;
	}
}

static HRESULT WINAPI object_flush(void *self)
{
	object *const mine = object_at(self, WHOLE_OBJECT);
	EnterCriticalSection(&mine->lock);
	drop_buffer(mine);
	effect_silence(&mine->sound);
	LeaveCriticalSection(&mine->lock);
	return S_OK;
}
static HRESULT WINAPI object_discontinuity(void *self, DWORD stream) { return (void)self, stream ? DMO_E_INVALIDSTREAMINDEX : S_OK; }
static HRESULT WINAPI object_resources(void *self) { return (void)self, S_OK; }
static HRESULT WINAPI object_input_status(void *self, DWORD stream, DWORD *flags)
{
	if (stream)
		return DMO_E_INVALIDSTREAMINDEX;
	if (!flags)
		return E_POINTER;
	*flags = object_at(self, WHOLE_OBJECT)->given ? 0 : DMO_INPUT_STATUSF_ACCEPT_DATA;
	return S_OK;
}

static HRESULT WINAPI object_input(void *self, DWORD stream, IMediaBuffer *buffer, DWORD flags, REFERENCE_TIME time, REFERENCE_TIME length)
{
	object *const mine = object_at(self, WHOLE_OBJECT);
	if (stream)
		return DMO_E_INVALIDSTREAMINDEX;
	if (!buffer)
		return E_POINTER;
	HRESULT status = S_OK;
	EnterCriticalSection(&mine->lock);
	if (!mine->ready) {
		status = DMO_E_TYPE_NOT_SET;
	} else if (mine->given) {
		status = DMO_E_NOTACCEPTING;
	} else {
		IMediaBuffer_AddRef(buffer);
		mine->given = buffer;
		mine->given_flags = flags;
		mine->time = time;
		mine->length = length;
	}
	LeaveCriticalSection(&mine->lock);
	return status;
}

static HRESULT output(object *self, DMO_OUTPUT_DATA_BUFFER *out)
{
	BYTE *from, *to;
	DWORD held, used, room;
	HRESULT status = IMediaBuffer_GetBufferAndLength(self->given, &from, &held);
	if (SUCCEEDED(status))
		status = IMediaBuffer_GetBufferAndLength(out->pBuffer, &to, &used);
	if (SUCCEEDED(status))
		status = IMediaBuffer_GetMaxLength(out->pBuffer, &room);
	if (FAILED(status))
		return status;
	const DWORD block = self->formats[0].nBlockAlign;
	DWORD size = held - self->read;
	if (size > room)
		size = room;
	size -= size % block;
	memcpy(to, from + self->read, size);
	run(self, to, size);
	if (!self->read) {
		out->dwStatus |= self->given_flags & (DMO_INPUT_DATA_BUFFERF_SYNCPOINT | DMO_INPUT_DATA_BUFFERF_TIME | DMO_INPUT_DATA_BUFFERF_TIMELENGTH);
		out->rtTimestamp = self->time;
		out->rtTimelength = self->length;
	}
	self->read += size;
	if (held - self->read < block)
		drop_buffer(self);
	else
		out->dwStatus |= DMO_OUTPUT_DATA_BUFFERF_INCOMPLETE;
	return IMediaBuffer_SetLength(out->pBuffer, size);
}

static HRESULT WINAPI object_output(void *self, DWORD flags, DWORD count, DMO_OUTPUT_DATA_BUFFER *buffers, DWORD *status)
{
	object *const mine = object_at(self, WHOLE_OBJECT);
	(void)flags;
	if (!status || (count && !buffers))
		return E_POINTER;
	*status = 0;
	if (count != 1)
		return E_INVALIDARG;
	buffers->dwStatus = 0;
	EnterCriticalSection(&mine->lock);
	HRESULT result = S_FALSE;
	if (!mine->ready)
		result = DMO_E_TYPE_NOT_SET;
	else if (mine->given && buffers->pBuffer)
		result = output(mine, buffers);
	LeaveCriticalSection(&mine->lock);
	return result;
}

static HRESULT WINAPI object_lock(void *self, LONG lock)
{
	object *const mine = object_at(self, WHOLE_OBJECT);
	if (lock)
		EnterCriticalSection(&mine->lock);
	else
		LeaveCriticalSection(&mine->lock);
	return S_OK;
}

static const void *const object_table[] = {object_query, object_reference, object_release, object_streams, object_stream_about, object_stream_about,
	object_type, object_type, object_set_input, object_set_output, object_input_now, object_output_now, object_input_size, object_output_size,
	object_latency, object_set_latency, object_flush, object_discontinuity, object_resources, object_resources, object_input_status,
	object_input, object_output, object_lock};

static HRESULT make(const description *about, IUnknown *outer, object **out);

static HRESULT WINAPI place_process(void *self, ULONG size, BYTE *data, REFERENCE_TIME time, DWORD flags)
{
	object *const mine = object_at(self, IN_PLACE);
	(void)time;
	if (flags & ~(DWORD)DMO_INPLACE_ZERO)
		return E_INVALIDARG;
	if (!data)
		return E_POINTER;
	HRESULT status = S_OK;
	EnterCriticalSection(&mine->lock);
	if (!mine->ready) {
		status = DMO_E_TYPE_NOT_SET;
	} else if (size % mine->formats[0].nBlockAlign) {
		status = E_INVALIDARG;
	} else {
		/* What comes in is silence, and what still sounds of it goes out. */
		if (flags & DMO_INPLACE_ZERO)
			memset(data, mine->formats[0].wBitsPerSample == 8 ? 0x80 : 0, size);
		run(mine, data, size);
	}
	LeaveCriticalSection(&mine->lock);
	return status;
}

static HRESULT WINAPI place_clone(void *self, IMediaObjectInPlace **out)
{
	object *const mine = object_at(self, IN_PLACE), *made;
	if (!out)
		return E_POINTER;
	*out = NULL;
	HRESULT status = make(mine->about, NULL, &made);
	if (FAILED(status))
		return status;
	EnterCriticalSection(&mine->lock);
	memcpy(made->values, mine->values, sizeof made->values);
	memcpy(made->formats, mine->formats, sizeof made->formats);
	memcpy(made->set, mine->set, sizeof made->set);
	made->preset = mine->preset;
	made->quality = mine->quality;
	apply(made);
	if (mine->ready)
		made->ready = effect_start(&made->sound, made->formats[0].nSamplesPerSec, made->formats[0].nChannels);
	if (made->ready != mine->ready)
		status = E_OUTOFMEMORY;
	LeaveCriticalSection(&mine->lock);
	if (FAILED(status))
		itself_release(made);
	else
		*out = (IMediaObjectInPlace *)&made->faces[IN_PLACE];
	return status;
}
static HRESULT WINAPI place_latency(void *self, REFERENCE_TIME *latency) { return (void)self, latency ? (*latency = 0, S_OK) : E_POINTER; }
static const void *const place_table[] = {place_query, place_reference, place_release, place_process, place_clone, place_latency};

/* ---- the parameters in a stream, and the pages of the object, which has none ---- */

static HRESULT WINAPI kept_class(void *self, CLSID *id) { return id ? (*id = *object_at(self, KEPT)->about->class_id, S_OK) : E_POINTER; }
static HRESULT WINAPI kept_dirty(void *self) { return (void)self, S_FALSE; }
static HRESULT WINAPI kept_load(void *self, IStream *stream)
{
	object *const mine = object_at(self, KEPT);
	DWORD values[EFFECT_VALUES], read = 0;
	const HRESULT status = IStream_Read(stream, values, mine->about->count * 4, &read);
	return FAILED(status) ? status : read != mine->about->count * 4 ? E_FAIL : settings_set(&mine->faces[SETTINGS], values);
}
static HRESULT WINAPI kept_save(void *self, IStream *stream, BOOL clear)
{
	object *const mine = object_at(self, KEPT);
	(void)clear;
	return IStream_Write(stream, mine->values, mine->about->count * 4, NULL);
}
static HRESULT WINAPI kept_size(void *self, ULARGE_INTEGER *size) { return size ? (size->QuadPart = object_at(self, KEPT)->about->count * 4, S_OK) : E_POINTER; }
static const void *const kept_table[] = {kept_query, kept_reference, kept_release, kept_class, kept_dirty, kept_load, kept_save, kept_size};

static HRESULT WINAPI pages_get(void *self, CAUUID *pages) { return (void)self, pages ? (pages->cElems = 0, pages->pElems = NULL, S_OK) : E_POINTER; }
static const void *const pages_table[] = {pages_query, pages_reference, pages_release, pages_get};

/* ---- the classes ---- */

static const void *const itself_table[] = {itself_query, itself_reference, itself_release};

static HRESULT make(const description *about, IUnknown *outer, object **out)
{
	static const void *const tables[FACES] = {itself_table, object_table, place_table, values_table, info_table, settings_table, kept_table, pages_table};
	object *const made = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	memcpy(made->faces, tables, sizeof made->faces);
	made->references = 1;
	made->outer = outer ? outer : (IUnknown *)made;
	made->about = about;
	made->quality = DSFX_I3DL2REVERB_QUALITY_DEFAULT;
	made->sound.kind = (enum effect_kind)(about - descriptions);
	for (DWORD each = 0; each < about->count; ++each)
		if (about->parameters[each].type == REAL)
			made->values[about->parameters[each].place].real = about->parameters[each].usual;
		else
			made->values[about->parameters[each].place].whole = (LONG)about->parameters[each].usual;
	apply(made);
	InitializeCriticalSection(&made->lock);
	InterlockedIncrement(&objects);
	*out = made;
	return S_OK;
}

typedef struct {
	IClassFactory face;
	const description *about;
} factory;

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
	object *made;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (outer && !IsEqualGUID(iid, &IID_IUnknown))
		return E_NOINTERFACE;
	HRESULT status = make(CONTAINING_RECORD(self, factory, face)->about, outer, &made);
	if (SUCCEEDED(status)) {
		status = itself_query(made, iid, out);
		itself_release(made);
	}
	return status;
}
static HRESULT WINAPI factory_lock(IClassFactory *self, BOOL lock) { return (void)self, lock ? InterlockedIncrement(&objects) : InterlockedDecrement(&objects), S_OK; }
static const IClassFactoryVtbl factory_table = {factory_query, factory_reference, factory_reference, factory_make, factory_lock};
static factory factories[EFFECT_KINDS];

__declspec(dllexport) HRESULT WINAPI DllGetClassObject(REFCLSID id, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	for (int kind = 0; kind < EFFECT_KINDS; ++kind)
		if (IsEqualGUID(id, descriptions[kind].class_id)) {
			factories[kind] = (factory){{(IClassFactoryVtbl *)&factory_table}, &descriptions[kind]};
			return factory_query(&factories[kind].face, iid, out);
		}
	return CLASS_E_CLASSNOTAVAILABLE;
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
