/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: the filter that turns sound into another format with the codecs of the system. */
#include "convert.h"
#include <msacm.h>

typedef struct {
	converter base;
	IAMStreamConfig config;
	IPersistPropertyBag bag;
	IPersistStream saved;
	/* The kind of format to give, and the one format the program told; NULL while the codecs choose. */
	DWORD tag;
	WAVEFORMATEX *told;
	HACMSTREAM stream;
	/* The end of a sample that is no whole block. */
	BYTE *kept;
	DWORD left, room;
	/* The time of the next sample when it has none itself. */
	REFERENCE_TIME next;
} sounds;

/* The format of a type, with the last member that older ones lack; from LocalAlloc. */
static WAVEFORMATEX *wave_of(const AM_MEDIA_TYPE *type)
{
	WAVEFORMATEX *made;
	if (!same(&type->majortype, &MEDIATYPE_Audio) || !same(&type->formattype, &FORMAT_WaveFormatEx) || !type->pbFormat || type->cbFormat < sizeof(PCMWAVEFORMAT) ||
		!(made = LocalAlloc(LPTR, max(type->cbFormat, sizeof *made))))
		return NULL;
	memcpy(made, type->pbFormat, type->cbFormat);
	if (made->wFormatTag != WAVE_FORMAT_PCM && sizeof *made + made->cbSize <= max(type->cbFormat, sizeof *made))
		return made;
	if (made->wFormatTag != WAVE_FORMAT_PCM) {
		LocalFree(made);
		return NULL;
	}
	made->cbSize = 0;
	return made;
}

static BOOL converts(const WAVEFORMATEX *from, const WAVEFORMATEX *to)
{
	return !acmStreamOpen(NULL, NULL, (WAVEFORMATEX *)from, (WAVEFORMATEX *)to, NULL, 0, 0, ACM_STREAMOPENF_QUERY);
}

static BOOL suggested(const WAVEFORMATEX *from, WAVEFORMATEX *out)
{
	*out = (WAVEFORMATEX){.wFormatTag = WAVE_FORMAT_PCM};
	if (from->wFormatTag == WAVE_FORMAT_PCM)
		*out = *from;
	return !acmFormatSuggest(NULL, (WAVEFORMATEX *)from, out, sizeof *out, ACM_FORMATSUGGESTF_WFORMATTAG) && converts(from, out);
}

static HRESULT give_wave(const WAVEFORMATEX *wave, AM_MEDIA_TYPE *out)
{
	WAVEFORMATEX *const made = CoTaskMemAlloc(sizeof *made + wave->cbSize);
	if (!made)
		return E_OUTOFMEMORY;
	memcpy(made, wave, sizeof *made + wave->cbSize);
	*out = (AM_MEDIA_TYPE){.majortype = MEDIATYPE_Audio, .subtype = MEDIASUBTYPE_PCM, .bFixedSizeSamples = TRUE, .lSampleSize = wave->nBlockAlign,
		.formattype = FORMAT_WaveFormatEx, .cbFormat = sizeof *made + wave->cbSize, .pbFormat = (BYTE *)made};
	out->subtype.Data1 = wave->wFormatTag;
	return S_OK;
}

/* ---- types ---- */

enum { PLAIN_FORMATS = 24 };

static WAVEFORMATEX plain_format(ULONG index)
{
	static const DWORD rates[] = {44100, 22050, 11025, 8000, 48000, 32000};
	const WORD channels = index % 2 ? 1 : 2, bits = index / 2 % 2 ? 8 : 16, block = channels * bits / 8;
	const DWORD rate = rates[index / 4];
	return (WAVEFORMATEX){WAVE_FORMAT_PCM, channels, rate, rate * block, block, bits, 0};
}

/* Goes through the formats of codecs until the one that is asked for. */
typedef struct {
	const WAVEFORMATEX *from;
	WAVEFORMATEX *found;
	DWORD tag;
	ULONG left;
} search;

static WAVEFORMATEX *copy_wave(const WAVEFORMATEX *wave)
{
	const WORD more = wave->wFormatTag == WAVE_FORMAT_PCM ? 0 : wave->cbSize;
	WAVEFORMATEX *const made = LocalAlloc(LMEM_FIXED, sizeof *made + more);
	if (made) {
		memcpy(made, wave, sizeof *made + more);
		made->cbSize = more;
	}
	return made;
}

static BOOL CALLBACK count_down(HACMDRIVERID driver, ACMFORMATDETAILSW *details, DWORD_PTR context, DWORD support)
{
	search *const mine = (search *)context;
	(void)driver, (void)support;
	if (details->pwfx->wFormatTag != mine->tag || (mine->from && !converts(mine->from, details->pwfx)) || mine->left--)
		return TRUE;
	mine->found = copy_wave(details->pwfx);
	return FALSE;
}

/* The format with an index of one kind, among those that `from` can become when there is one; from LocalAlloc. */
static WAVEFORMATEX *codec_format(const WAVEFORMATEX *from, DWORD tag, ULONG index)
{
	search mine = {.from = from, .tag = tag, .left = index};
	DWORD size = 0;
	acmMetrics(NULL, ACM_METRIC_MAX_SIZE_FORMAT, &size);
	size = max(size, sizeof *from + (from ? from->cbSize : 0));
	WAVEFORMATEX *const wave = LocalAlloc(LPTR, size);
	if (!wave)
		return NULL;
	if (from)
		memcpy(wave, from, sizeof *from + from->cbSize);
	else
		*wave = (WAVEFORMATEX){.wFormatTag = tag};
	ACMFORMATDETAILSW details = {.cbStruct = sizeof details, .pwfx = wave, .cbwfx = size, .dwFormatTag = from ? WAVE_FORMAT_UNKNOWN : tag};
	acmFormatEnumW(NULL, &details, count_down, (DWORD_PTR)&mine, from ? ACM_FORMATENUMF_CONVERT : ACM_FORMATENUMF_WFORMATTAG);
	LocalFree(wave);
	return mine.found;
}

/* The format a codec gives by itself comes first, then all that can be had. */
static WAVEFORMATEX *format_at(const WAVEFORMATEX *from, DWORD tag, ULONG index)
{
	WAVEFORMATEX plain;
	if (tag != WAVE_FORMAT_PCM)
		return codec_format(from, tag, from && index ? index - 1 : index);
	if (from && !index)
		return suggested(from, &plain) ? copy_wave(&plain) : NULL;
	if (from && from->wFormatTag != WAVE_FORMAT_PCM)
		return codec_format(from, tag, index - 1);
	for (ULONG at = 0; at < PLAIN_FORMATS; ++at) {
		plain = plain_format(at);
		if (from ? converts(from, &plain) && !--index : !index--)
			return copy_wave(&plain);
	}
	return NULL;
}

static HRESULT offer(sounds *self, const WAVEFORMATEX *from, ULONG index, AM_MEDIA_TYPE *out)
{
	WAVEFORMATEX *const found = self->told && !index ? copy_wave(self->told) : format_at(from, self->tag, index);
	const HRESULT status = found ? give_wave(found, out) : VFW_S_NO_MORE_ITEMS;
	LocalFree(found);
	return status;
}

static HRESULT offer_alone(converter *self, ULONG index, AM_MEDIA_TYPE *out) { return offer((sounds *)self, NULL, index, out); }

static HRESULT sounds_offer(converter *self, ULONG index, AM_MEDIA_TYPE *out)
{
	WAVEFORMATEX *const from = wave_of(&input_of(self)->type);
	const HRESULT status = from ? offer((sounds *)self, from, index, out) : E_OUTOFMEMORY;
	LocalFree(from);
	return status;
}

static HRESULT sounds_takes(converter *self, const AM_MEDIA_TYPE *type)
{
	WAVEFORMATEX *const wave = wave_of(type);
	WAVEFORMATEX plain;
	const BOOL good = wave && suggested(wave, &plain);
	(void)self;
	LocalFree(wave);
	return good ? S_OK : VFW_E_INVALIDMEDIATYPE;
}

static HRESULT sounds_gives(converter *self, const AM_MEDIA_TYPE *type)
{
	WAVEFORMATEX *const from = wave_of(&input_of(self)->type), *const to = wave_of(type);
	const BOOL good = from && to && converts(from, to);
	LocalFree(from);
	LocalFree(to);
	return good ? S_OK : VFW_E_TYPE_NOT_ACCEPTED;
}

/* ---- the stream ---- */

/* A quarter of a second. */
static LONG sounds_room(converter *self)
{
	const WAVEFORMATEX *const wave = (const WAVEFORMATEX *)output_of(self)->type.pbFormat;
	return max(wave->nAvgBytesPerSec / 4, wave->nBlockAlign);
}

static HRESULT sounds_begin(converter *self)
{
	sounds *const mine = (sounds *)self;
	WAVEFORMATEX *const from = wave_of(&input_of(self)->type), *const to = wave_of(&output_of(self)->type);
	const MMRESULT error = from && to ? acmStreamOpen(&mine->stream, NULL, from, to, NULL, 0, 0, ACM_STREAMOPENF_NONREALTIME) : MMSYSERR_NOMEM;
	LocalFree(from);
	LocalFree(to);
	return error ? VFW_E_TYPE_NOT_ACCEPTED : S_OK;
}

static void sounds_end(converter *self)
{
	sounds *const mine = (sounds *)self;
	acmStreamClose(mine->stream, 0);
	mine->stream = NULL;
}

static void sounds_forget(converter *self) { ((sounds *)self)->left = 0; }

/* Puts a sample behind what is left of the last one. */
static BOOL gather_bytes(sounds *self, const BYTE *bytes, DWORD size)
{
	if (self->room - self->left < size) {
		BYTE *const grown = LocalAlloc(LMEM_FIXED, self->left + size);
		if (!grown)
			return FALSE;
		if (self->left)
			memcpy(grown, self->kept, self->left);
		LocalFree(self->kept);
		self->kept = grown;
		self->room = self->left + size;
	}
	memcpy(self->kept + self->left, bytes, size);
	self->left += size;
	return TRUE;
}

/* Fills one sample and says how many bytes that took. */
static HRESULT fill(sounds *self, IMediaSample *to, DWORD at, DWORD *used, DWORD *made)
{
	ACMSTREAMHEADER header = {.cbStruct = sizeof header, .pbSrc = self->kept + at, .cbSrcLength = self->left - at, .cbDstLength = IMediaSample_GetSize(to)};
	HRESULT status = IMediaSample_GetPointer(to, &header.pbDst);
	*used = *made = 0;
	if (FAILED(status))
		return status;
	if (acmStreamPrepareHeader(self->stream, &header, 0))
		return E_FAIL;
	if (!acmStreamConvert(self->stream, &header, ACM_STREAMCONVERTF_BLOCKALIGN)) {
		*used = header.cbSrcLengthUsed;
		*made = header.cbDstLengthUsed;
	} else
		status = E_FAIL;
	header.cbSrcLength = self->left - at;
	header.cbDstLength = IMediaSample_GetSize(to);
	acmStreamUnprepareHeader(self->stream, &header, 0);
	return status;
}

static HRESULT sounds_convert(converter *self, IMediaSample *sample)
{
	sounds *const mine = (sounds *)self;
	pin *const output = output_of(self);
	const DWORD size = IMediaSample_GetActualDataLength(sample);
	REFERENCE_TIME start = mine->next, stop = mine->next;
	DWORD at = 0, used, made;
	BOOL first = TRUE;
	BYTE *bytes;
	HRESULT status;
	if (SUCCEEDED(IMediaSample_GetTime(sample, &start, &stop)))
		mine->next = stop;
	else
		start = mine->next;
	if (FAILED(status = IMediaSample_GetPointer(sample, &bytes)))
		return status;
	if (!gather_bytes(mine, bytes, size))
		return E_OUTOFMEMORY;
	while (status == S_OK && at < mine->left) {
		IMediaSample *next;
		if (FAILED(status = take_output(self, &next)))
			break;
		if (SUCCEEDED(status = fill(mine, next, at, &used, &made)) && made) {
			const WAVEFORMATEX *const wave = (const WAVEFORMATEX *)output->type.pbFormat;
			stop = start + (REFERENCE_TIME)made * 10000000 / max(wave->nAvgBytesPerSec, 1);
			IMediaSample_SetActualDataLength(next, made);
			IMediaSample_SetTime(next, &start, &stop);
			IMediaSample_SetSyncPoint(next, IMediaSample_IsSyncPoint(sample) == S_OK);
			IMediaSample_SetDiscontinuity(next, first && IMediaSample_IsDiscontinuity(sample) == S_OK);
			status = deliver(output, next);
			start = stop;
			first = FALSE;
		}
		IMediaSample_Release(next);
		at += used;
		if (!used)
			break;
	}
	if (FAILED(status))
		mine->left = 0;
	else {
		mine->left -= at;
		memmove(mine->kept, mine->kept + at, mine->left);
	}
	return status;
}

/* ---- the format the program tells ---- */

static sounds *of_config(IAMStreamConfig *face) { return CONTAINING_RECORD(face, sounds, config); }
static HRESULT WINAPI config_query(IAMStreamConfig *face, REFIID iid, void **out) { return IPin_QueryInterface(&output_of(&of_config(face)->base)->face, iid, out); }
static ULONG WINAPI config_reference(IAMStreamConfig *face) { return IPin_AddRef(&output_of(&of_config(face)->base)->face); }
static ULONG WINAPI config_release(IAMStreamConfig *face) { return IPin_Release(&output_of(&of_config(face)->base)->face); }

static HRESULT WINAPI config_set(IAMStreamConfig *face, AM_MEDIA_TYPE *type)
{
	sounds *const mine = of_config(face);
	pin *const input = input_of(&mine->base), *const output = output_of(&mine->base);
	if (!type)
		return E_POINTER;
	if (!input->peer)
		return VFW_E_NOT_CONNECTED;
	if (mine->base.filter.state != State_Stopped)
		return VFW_E_NOT_STOPPED;
	WAVEFORMATEX *const from = wave_of(&input->type), *const to = wave_of(type);
	const HRESULT status = !to || to->wFormatTag != mine->tag ? VFW_E_INVALIDMEDIATYPE : !from || !converts(from, to) ? E_FAIL : S_OK;
	LocalFree(from);
	if (FAILED(status)) {
		LocalFree(to);
		return status;
	}
	LocalFree(mine->told);
	mine->told = to;
	return output->peer && mine->base.filter.graph ? IFilterGraph_Reconnect(mine->base.filter.graph, &output->face) : S_OK;
}

static HRESULT give_type(sounds *self, ULONG index, AM_MEDIA_TYPE **out)
{
	AM_MEDIA_TYPE found;
	const HRESULT status = input_of(&self->base)->peer ? sounds_offer(&self->base, index, &found) : offer_alone(&self->base, index, &found);
	*out = NULL;
	if (status != S_OK)
		return status;
	if (!(*out = CoTaskMemAlloc(sizeof found))) {
		clear_type(&found);
		return E_OUTOFMEMORY;
	}
	**out = found;
	return S_OK;
}

static HRESULT WINAPI config_get(IAMStreamConfig *face, AM_MEDIA_TYPE **out)
{
	sounds *const mine = of_config(face);
	return !out ? E_POINTER : input_of(&mine->base)->peer ? give_type(mine, 0, out) : VFW_E_NOT_CONNECTED;
}

static HRESULT WINAPI config_count(IAMStreamConfig *face, int *count, int *size)
{
	AM_MEDIA_TYPE *type;
	if (!count || !size)
		return E_POINTER;
	*size = sizeof(AUDIO_STREAM_CONFIG_CAPS);
	for (*count = 0; give_type(of_config(face), *count, &type) == S_OK; ++*count)
		delete_type(type);
	return S_OK;
}

static HRESULT WINAPI config_caps(IAMStreamConfig *face, int index, AM_MEDIA_TYPE **out, BYTE *caps)
{
	if (index < 0)
		return E_INVALIDARG;
	if (!out || !caps)
		return E_POINTER;
	const HRESULT status = give_type(of_config(face), index, out);
	if (status != S_OK)
		return status == VFW_S_NO_MORE_ITEMS ? S_FALSE : status;
	((AUDIO_STREAM_CONFIG_CAPS *)caps)->guid = MEDIATYPE_Audio;
	return S_OK;
}

static IAMStreamConfigVtbl config_table = {config_query, config_reference, config_release, config_set, config_get, config_count, config_caps};

static HRESULT sounds_query_output(converter *self, REFIID iid, void **out)
{
	if (!same(iid, &IID_IAMStreamConfig))
		return E_NOINTERFACE;
	*out = &((sounds *)self)->config;
	IAMStreamConfig_AddRef((IAMStreamConfig *)*out);
	return S_OK;
}

/* ---- what is kept with a graph ---- */

/* The kind of format is told once. */
static HRESULT tell_kind(sounds *self, DWORD tag)
{
	if (self->tag != WAVE_FORMAT_PCM)
		return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
	self->tag = tag;
	return S_OK;
}

static sounds *of_bag(IPersistPropertyBag *face) { return CONTAINING_RECORD(face, sounds, bag); }
static HRESULT WINAPI bag_query(IPersistPropertyBag *face, REFIID iid, void **out) { return query_joint(&of_bag(face)->base.filter.joint, iid, out); }
static ULONG WINAPI bag_reference(IPersistPropertyBag *face) { return reference_joint(&of_bag(face)->base.filter.joint); }
static ULONG WINAPI bag_release(IPersistPropertyBag *face) { return release_joint(&of_bag(face)->base.filter.joint); }
static HRESULT give_class(CLSID *out) { return out ? *out = CLSID_ACMWrapper, S_OK : E_POINTER; }
static HRESULT WINAPI bag_class(IPersistPropertyBag *face, CLSID *out) { return (void)face, give_class(out); }
static HRESULT WINAPI bag_new(IPersistPropertyBag *face) { return tell_kind(of_bag(face), WAVE_FORMAT_PCM); }

static HRESULT WINAPI bag_load(IPersistPropertyBag *face, IPropertyBag *from, IErrorLog *log)
{
	VARIANT value;
	if (!from)
		return E_POINTER;
	V_VT(&value) = VT_I4;
	V_I4(&value) = 0;
	const HRESULT status = IPropertyBag_Read(from, L"AcmId", &value, log);
	return FAILED(status) ? status : tell_kind(of_bag(face), V_I4(&value));
}

static HRESULT WINAPI bag_save(IPersistPropertyBag *face, IPropertyBag *to, BOOL clean, BOOL all) { return (void)face, (void)to, (void)clean, (void)all, E_NOTIMPL; }
static IPersistPropertyBagVtbl bag_table = {bag_query, bag_reference, bag_release, bag_class, bag_new, bag_load, bag_save};

/* A version in letters, then the size of the rest and the kind of format. */
typedef struct {
	WCHAR version[12];
	DWORD size, tag;
} kept_sounds;

static sounds *of_saved(IPersistStream *face) { return CONTAINING_RECORD(face, sounds, saved); }
static HRESULT WINAPI saved_query(IPersistStream *face, REFIID iid, void **out) { return query_joint(&of_saved(face)->base.filter.joint, iid, out); }
static ULONG WINAPI saved_reference(IPersistStream *face) { return reference_joint(&of_saved(face)->base.filter.joint); }
static ULONG WINAPI saved_release(IPersistStream *face) { return release_joint(&of_saved(face)->base.filter.joint); }
static HRESULT WINAPI saved_class(IPersistStream *face, CLSID *out) { return (void)face, give_class(out); }
static HRESULT WINAPI saved_dirty(IPersistStream *face) { return (void)face, S_FALSE; }

static HRESULT WINAPI saved_load(IPersistStream *face, IStream *from)
{
	kept_sounds kept;
	ULONG got = 0;
	if (!from)
		return E_POINTER;
	const HRESULT status = IStream_Read(from, &kept, sizeof kept, &got);
	if (FAILED(status))
		return status;
	return got == sizeof kept && kept.size == sizeof kept - FIELD_OFFSET(kept_sounds, size) ? tell_kind(of_saved(face), LOWORD(kept.tag)) : E_FAIL;
}

static HRESULT WINAPI saved_save(IPersistStream *face, IStream *to, BOOL clean)
{
	kept_sounds kept = {.size = sizeof kept - FIELD_OFFSET(kept_sounds, size), .tag = of_saved(face)->tag};
	(void)clean;
	memcpy(kept.version, L"00000000000 ", sizeof kept.version);
	return to ? IStream_Write(to, &kept, sizeof kept, NULL) : E_POINTER;
}

static HRESULT WINAPI saved_size(IPersistStream *face, ULARGE_INTEGER *out) { return (void)face, out ? out->QuadPart = sizeof(kept_sounds), S_OK : E_POINTER; }
static IPersistStreamVtbl saved_table = {saved_query, saved_reference, saved_release, saved_class, saved_dirty, saved_load, saved_save, saved_size};

static HRESULT sounds_query(converter *self, REFIID iid, void **out)
{
	sounds *const mine = (sounds *)self;
	*out = same(iid, &IID_IPersistPropertyBag) ? (void *)&mine->bag : same(iid, &IID_IPersistStream) ? (void *)&mine->saved : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IUnknown_AddRef((IUnknown *)*out);
	return S_OK;
}

static void sounds_destroy(converter *self)
{
	LocalFree(((sounds *)self)->told);
	LocalFree(((sounds *)self)->kept);
}

static const conversion sounds_how = {.input_name = L"Input", .output_name = L"Output", .takes = sounds_takes, .gives = sounds_gives, .offer = sounds_offer,
	.room = sounds_room, .begin = sounds_begin, .end = sounds_end, .convert = sounds_convert, .forget = sounds_forget, .query = sounds_query,
	.query_output = sounds_query_output, .destroy = sounds_destroy, .offer_alone = offer_alone};

HRESULT make_sounds(IUnknown *outer, REFIID iid, void **out)
{
	sounds *const made = (sounds *)make_converter(sizeof *made, &CLSID_ACMWrapper, outer, &sounds_how);
	if (made) {
		made->config.lpVtbl = &config_table;
		made->bag.lpVtbl = &bag_table;
		made->saved.lpVtbl = &saved_table;
		made->tag = WAVE_FORMAT_PCM;
	}
	return hand_over((filter *)made, iid, out);
}
