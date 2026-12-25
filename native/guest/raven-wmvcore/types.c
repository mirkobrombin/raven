/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Types of streams: how they are stored, what they can be decoded into, and the objects that carry a type. */
#include "wmvcore.h"

static const struct {
	DWORD format;
	const GUID *subtype;
	WORD bits;
	DWORD code;
} pictures[] = {
	{RAVEN_MEDIA_NV12, &MEDIASUBTYPE_NV12, 12, MAKEFOURCC('N', 'V', '1', '2')}, {RAVEN_MEDIA_YV12, &MEDIASUBTYPE_YV12, 12, MAKEFOURCC('Y', 'V', '1', '2')},
	{RAVEN_MEDIA_I420, &MEDIASUBTYPE_IYUV, 12, MAKEFOURCC('I', 'Y', 'U', 'V')}, {RAVEN_MEDIA_YUY2, &MEDIASUBTYPE_YUY2, 16, MAKEFOURCC('Y', 'U', 'Y', '2')},
	{RAVEN_MEDIA_UYVY, &MEDIASUBTYPE_UYVY, 16, MAKEFOURCC('U', 'Y', 'V', 'Y')}, {RAVEN_MEDIA_BGRX, &MEDIASUBTYPE_RGB32, 32, BI_RGB},
	{RAVEN_MEDIA_BGR, &MEDIASUBTYPE_RGB24, 24, BI_RGB}, {RAVEN_MEDIA_BGR16, &MEDIASUBTYPE_RGB565, 16, BI_BITFIELDS}
};
enum { FIRST_PICTURE = 6 };

/* The first member of every type whose identifier only differs there: a format tag or the four letters of a codec. */
static GUID numbered(DWORD value)
{
	GUID made = MEDIASUBTYPE_PCM;
	made.Data1 = value;
	return made;
}

void clear_type(WM_MEDIA_TYPE *type) { LocalFree(type); }

/* A type and its format in one piece. */
static WM_MEDIA_TYPE *make_type(DWORD size)
{
	WM_MEDIA_TYPE *const made = LocalAlloc(LPTR, sizeof *made + size);
	if (made) {
		made->cbFormat = size;
		made->pbFormat = (BYTE *)(made + 1);
	}
	return made;
}

WM_MEDIA_TYPE *copy_type(const WM_MEDIA_TYPE *from)
{
	const DWORD size = from->pbFormat ? from->cbFormat : 0;
	WM_MEDIA_TYPE *const made = make_type(size);
	if (made) {
		BYTE *const format = made->pbFormat;
		*made = *from;
		made->pUnk = NULL;
		made->cbFormat = size;
		made->pbFormat = format;
		if (size)
			memcpy(format, from->pbFormat, size);
	}
	return made;
}

HRESULT give_type(const WM_MEDIA_TYPE *type, WM_MEDIA_TYPE *to, DWORD *size)
{
	const DWORD needed = sizeof *type + type->cbFormat, room = size ? *size : 0;
	if (!size)
		return E_POINTER;
	*size = needed;
	if (!to)
		return S_OK;
	if (room < needed)
		return ASF_BUFFER_TOO_SMALL;
	*to = *type;
	to->pbFormat = type->cbFormat ? (BYTE *)(to + 1) : NULL;
	memcpy(to + 1, type->pbFormat, type->cbFormat);
	return S_OK;
}

/* ---- how streams are stored ---- */

static DWORD video_code(DWORD format)
{
	switch (format) {
	case RAVEN_MEDIA_WMV1: return MAKEFOURCC('W', 'M', 'V', '1');
	case RAVEN_MEDIA_WMV2: return MAKEFOURCC('W', 'M', 'V', '2');
	case RAVEN_MEDIA_WMV3: return MAKEFOURCC('W', 'M', 'V', '3');
	case RAVEN_MEDIA_VC1: return MAKEFOURCC('W', 'V', 'C', '1');
	case RAVEN_MEDIA_MPEG4: return MAKEFOURCC('M', 'P', '4', 'S');
	case RAVEN_MEDIA_MJPEG: return MAKEFOURCC('M', 'J', 'P', 'G');
	case RAVEN_MEDIA_H264: return MAKEFOURCC('H', '2', '6', '4');
	}
	return 0;
}

static WORD audio_tag(DWORD format)
{
	switch (format) {
	case RAVEN_MEDIA_PCM: return WAVE_FORMAT_PCM;
	case RAVEN_MEDIA_FLOAT: return WAVE_FORMAT_IEEE_FLOAT;
	case RAVEN_MEDIA_MP3: return WAVE_FORMAT_MPEGLAYER3;
	case RAVEN_MEDIA_WMA2: return WAVE_FORMAT_WMAUDIO2;
	case RAVEN_MEDIA_WMA3: return WAVE_FORMAT_WMAUDIO3;
	case RAVEN_MEDIA_WMA_LOSSLESS: return WAVE_FORMAT_WMAUDIO_LOSSLESS;
	}
	return 0;
}

static void describe_picture(VIDEOINFOHEADER *info, const RavenMediaStreamAbout *about)
{
	info->rcSource.right = info->rcTarget.right = about->width;
	info->rcSource.bottom = info->rcTarget.bottom = about->height;
	if (about->rate_numerator)
		info->AvgTimePerFrame = (REFERENCE_TIME)about->rate_denominator * 10000000 / about->rate_numerator;
}

static WM_MEDIA_TYPE *stored_video(const RavenMediaStreamAbout *about, const header_stream *stream)
{
	const DWORD size = stream && stream->format ? stream->size : sizeof(BITMAPINFOHEADER);
	WM_MEDIA_TYPE *const made = make_type(FIELD_OFFSET(VIDEOINFOHEADER, bmiHeader) + size);
	VIDEOINFOHEADER *info;
	if (!made)
		return NULL;
	info = (VIDEOINFOHEADER *)made->pbFormat;
	describe_picture(info, about);
	info->dwBitRate = stream && stream->bits_per_second ? stream->bits_per_second : about->bits_per_second;
	if (stream && stream->format)
		memcpy(&info->bmiHeader, stream->format, size);
	else {
		info->bmiHeader.biSize = sizeof info->bmiHeader;
		info->bmiHeader.biWidth = about->width;
		info->bmiHeader.biHeight = about->height;
		info->bmiHeader.biPlanes = 1;
		info->bmiHeader.biBitCount = 24;
		info->bmiHeader.biCompression = video_code(about->format);
		info->bmiHeader.biSizeImage = about->width * about->height * 3;
	}
	made->majortype = MEDIATYPE_Video;
	made->subtype = numbered(info->bmiHeader.biCompression);
	made->bTemporalCompression = TRUE;
	made->formattype = FORMAT_VideoInfo;
	return made;
}

WM_MEDIA_TYPE *stored_type(const RavenMediaStreamAbout *about, const header_stream *stream)
{
	WM_MEDIA_TYPE *made;
	WAVEFORMATEX *format;
	if (about->video)
		return stored_video(about, stream);
	if (!(made = make_type(stream && stream->format ? stream->size : sizeof *format)))
		return NULL;
	format = (WAVEFORMATEX *)made->pbFormat;
	if (stream && stream->format)
		memcpy(format, stream->format, stream->size);
	else {
		format->wFormatTag = audio_tag(about->format);
		format->nChannels = (WORD)about->channels;
		format->nSamplesPerSec = about->rate;
		format->nAvgBytesPerSec = about->bits_per_second / 8;
		format->nBlockAlign = (WORD)(about->block ? about->block : 1);
		format->wBitsPerSample = (WORD)about->bits;
	}
	made->majortype = MEDIATYPE_Audio;
	made->subtype = numbered(format->wFormatTag);
	made->bFixedSizeSamples = TRUE;
	made->lSampleSize = format->nBlockAlign;
	made->formattype = FORMAT_WaveFormatEx;
	return made;
}

/* ---- what streams are decoded into ---- */

static LONG height_of(const BITMAPINFOHEADER *picture) { return picture->biHeight < 0 ? -picture->biHeight : picture->biHeight; }

static int picture_index(const GUID *subtype)
{
	int index;
	if (same(subtype, &WMMEDIASUBTYPE_I420))
		subtype = &MEDIASUBTYPE_IYUV;
	for (index = 0; index < ARRAYSIZE(pictures) && !same(pictures[index].subtype, subtype); ++index)
		;
	return index < ARRAYSIZE(pictures) ? index : -1;
}

/* The distance between two lines, which are whole double words, and what the whole picture takes. */
static LONG stride_of(int index, LONG width) { return pictures[index].bits == 12 ? (width + 3) & ~3 : (width * pictures[index].bits + 31) / 32 * 4; }
static DWORD picture_bytes(int index, LONG width, LONG height)
{
	const DWORD plane = stride_of(index, width) * (pictures[index].bits == 12 ? (height + 1) & ~1 : height);
	return pictures[index].bits == 12 ? plane / 2 * 3 : plane;
}

static WM_MEDIA_TYPE *decoded_video(const RavenMediaStreamAbout *about, int index)
{
	WM_MEDIA_TYPE *const made = make_type(sizeof(VIDEOINFOHEADER) + (pictures[index].code == BI_BITFIELDS ? 3 * sizeof(DWORD) : 0));
	VIDEOINFOHEADER *info;
	if (!made)
		return NULL;
	info = (VIDEOINFOHEADER *)made->pbFormat;
	describe_picture(info, about);
	info->bmiHeader.biSize = sizeof info->bmiHeader;
	info->bmiHeader.biWidth = about->width;
	info->bmiHeader.biHeight = about->height;
	info->bmiHeader.biPlanes = 1;
	info->bmiHeader.biBitCount = pictures[index].bits;
	info->bmiHeader.biCompression = pictures[index].code;
	info->bmiHeader.biSizeImage = picture_bytes(index, about->width, about->height);
	if (info->AvgTimePerFrame)
		info->dwBitRate = (DWORD)((ULONGLONG)info->bmiHeader.biSizeImage * 8 * 10000000 / info->AvgTimePerFrame);
	if (pictures[index].code == BI_BITFIELDS) {
		DWORD *const masks = (DWORD *)(info + 1);
		masks[0] = 0xf800;
		masks[1] = 0x07e0;
		masks[2] = 0x001f;
	}
	made->majortype = MEDIATYPE_Video;
	made->subtype = *pictures[index].subtype;
	made->bFixedSizeSamples = TRUE;
	made->lSampleSize = info->bmiHeader.biSizeImage;
	made->formattype = FORMAT_VideoInfo;
	return made;
}

static WM_MEDIA_TYPE *decoded_audio(const RavenMediaStreamAbout *about)
{
	WM_MEDIA_TYPE *const made = make_type(sizeof(WAVEFORMATEX));
	WAVEFORMATEX *format;
	if (!made)
		return NULL;
	format = (WAVEFORMATEX *)made->pbFormat;
	format->wFormatTag = WAVE_FORMAT_PCM;
	format->nChannels = (WORD)about->channels;
	format->nSamplesPerSec = about->rate;
	format->wBitsPerSample = 16;
	format->nBlockAlign = format->nChannels * 2;
	format->nAvgBytesPerSec = format->nSamplesPerSec * format->nBlockAlign;
	made->majortype = MEDIATYPE_Audio;
	made->subtype = MEDIASUBTYPE_PCM;
	made->bFixedSizeSamples = TRUE;
	made->lSampleSize = format->nBlockAlign;
	made->formattype = FORMAT_WaveFormatEx;
	return made;
}

DWORD decoded_count(const RavenMediaStreamAbout *about) { return about->video ? ARRAYSIZE(pictures) : 1; }
WM_MEDIA_TYPE *decoded_type(const RavenMediaStreamAbout *about, DWORD index) { return about->video ? decoded_video(about, index) : decoded_audio(about); }
WM_MEDIA_TYPE *first_type(const RavenMediaStreamAbout *about) { return decoded_type(about, about->video ? FIRST_PICTURE : 0); }

BOOL choose_type(const RavenMediaStreamAbout *about, const WM_MEDIA_TYPE *type, RavenMediaChoice *choice)
{
	memset(choice, 0, sizeof *choice);
	choice->kind = RAVEN_MEDIA_DECODED;
	if (about->video) {
		const VIDEOINFOHEADER *const info = (const VIDEOINFOHEADER *)type->pbFormat;
		const int index = picture_index(&type->subtype);
		if (!same(&type->majortype, &MEDIATYPE_Video) || !same(&type->formattype, &FORMAT_VideoInfo) || type->cbFormat < sizeof *info || index < 0 ||
			info->bmiHeader.biWidth <= 0 || !info->bmiHeader.biHeight)
			return FALSE;
		choice->format = pictures[index].format;
		if ((UINT32)info->bmiHeader.biWidth != about->width || (UINT32)height_of(&info->bmiHeader) != about->height) {
			choice->width = info->bmiHeader.biWidth;
			choice->height = height_of(&info->bmiHeader);
		}
	} else {
		const WAVEFORMATEX *const format = (const WAVEFORMATEX *)type->pbFormat;
		BOOL real;
		if (!same(&type->majortype, &MEDIATYPE_Audio) || !same(&type->formattype, &FORMAT_WaveFormatEx) || type->cbFormat < sizeof *format - sizeof format->cbSize)
			return FALSE;
		real = same(&type->subtype, &MEDIASUBTYPE_IEEE_FLOAT);
		if ((!real && !same(&type->subtype, &MEDIASUBTYPE_PCM)) || !format->nChannels || !format->nSamplesPerSec || (real && format->wBitsPerSample != 32))
			return FALSE;
		choice->format = real ? RAVEN_MEDIA_FLOAT : RAVEN_MEDIA_PCM;
		choice->rate = format->nSamplesPerSec;
		choice->channels = format->nChannels;
		choice->bits = format->wBitsPerSample;
	}
	return TRUE;
}

DWORD largest_sample(const WM_MEDIA_TYPE *type)
{
	if (same(&type->majortype, &MEDIATYPE_Audio))
		return ((const WAVEFORMATEX *)type->pbFormat)->nAvgBytesPerSec;
	return ((const VIDEOINFOHEADER *)type->pbFormat)->bmiHeader.biSizeImage;
}

void copy_sample(const WM_MEDIA_TYPE *type, const BYTE *from, BYTE *to, DWORD size)
{
	const BITMAPINFOHEADER *const picture = &((const VIDEOINFOHEADER *)type->pbFormat)->bmiHeader;
	const int index = same(&type->majortype, &MEDIATYPE_Video) ? picture_index(&type->subtype) : -1;
	LONG stride, line;
	if (index < 0 || picture->biHeight < 0 || (picture->biCompression != BI_RGB && picture->biCompression != BI_BITFIELDS)) {
		memcpy(to, from, size);
		return;
	}
	stride = stride_of(index, picture->biWidth);
	for (line = 0; line < picture->biHeight && (DWORD)((line + 1) * stride) <= size; ++line)
		memcpy(to + (picture->biHeight - 1 - line) * stride, from + line * stride, stride);
}

/* ---- a type as an object ---- */

typedef struct {
	IWMOutputMediaProps face;
	LONG references;
	WM_MEDIA_TYPE *type;
} properties;

static HRESULT WINAPI properties_query(IWMOutputMediaProps *self, REFIID iid, void **out)
{
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IWMMediaProps) || same(iid, &IID_IWMOutputMediaProps) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IWMOutputMediaProps_AddRef(self);
	return S_OK;
}
static ULONG WINAPI properties_reference(IWMOutputMediaProps *self) { return (ULONG)InterlockedIncrement(&((properties *)self)->references); }
static ULONG WINAPI properties_release(IWMOutputMediaProps *self)
{
	const LONG left = InterlockedDecrement(&((properties *)self)->references);
	if (!left) {
		clear_type(((properties *)self)->type);
		LocalFree(self);
	}
	return (ULONG)left;
}
static HRESULT WINAPI properties_kind(IWMOutputMediaProps *self, GUID *out)
{
	*out = ((properties *)self)->type->majortype;
	return S_OK;
}
static HRESULT WINAPI properties_type(IWMOutputMediaProps *self, WM_MEDIA_TYPE *to, DWORD *size) { return give_type(((properties *)self)->type, to, size); }
static HRESULT WINAPI properties_set_type(IWMOutputMediaProps *self, WM_MEDIA_TYPE *type)
{
	WM_MEDIA_TYPE *const made = type ? copy_type(type) : NULL;
	if (!made)
		return type ? E_OUTOFMEMORY : E_POINTER;
	clear_type(((properties *)self)->type);
	((properties *)self)->type = made;
	return S_OK;
}
/* Neither name is ever anything but empty for a file that is read. */
static HRESULT WINAPI properties_name(IWMOutputMediaProps *self, WCHAR *to, WORD *room)
{
	DWORD size = room ? *room : 0;
	const HRESULT status = give_text(L"", to, room ? &size : NULL);
	if (room)
		*room = (WORD)size;
	return (void)self, status;
}
static const IWMOutputMediaPropsVtbl properties_table = {properties_query, properties_reference, properties_release, properties_kind, properties_type,
	properties_set_type, properties_name, properties_name};

HRESULT make_properties(const WM_MEDIA_TYPE *type, IWMOutputMediaProps **out)
{
	properties *const self = LocalAlloc(LPTR, sizeof *self);
	if (!self || !type || !(self->type = copy_type(type))) {
		LocalFree(self);
		return E_OUTOFMEMORY;
	}
	self->face.lpVtbl = (IWMOutputMediaPropsVtbl *)&properties_table;
	self->references = 1;
	*out = &self->face;
	return S_OK;
}
