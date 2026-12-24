/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: the filter that splits a media file into its streams and decodes them, both on the host. It pulls the file from
 * the filter before it, hands the host the parts that it asks for, and has a thread for each stream that somebody shows. */
#include "quartz.h"
#include "../../nt/raven_media.h"

enum { LONGEST_READ = 0x40000, MOST_STREAMS = 32 };

typedef struct splitter splitter;

typedef struct {
	pin pin;
	IMediaSeeking seeking;
	DWORD index;
	RavenMediaStreamAbout about;
	HANDLE thread;
	/* The bytes of the sample on its way, when they cannot go straight into a buffer of the next filter. */
	BYTE *bytes;
	SIZE_T room;
} output;

struct splitter {
	filter filter;
	IAsyncReader *file;
	LONGLONG size, duration;
	HANDLE media, news, pump;
	BYTE *buffer;
	/* The threads of the streams wait here until the host says something new. */
	CRITICAL_SECTION lock;
	CONDITION_VARIABLE changed;
	ULONG turn;
	BOOL leaving;
	/* Where the streams start and end, and how fast they run. */
	CRITICAL_SECTION seeks;
	LONGLONG from, until;
	double rate;
	BOOL starts;
};

static splitter *splitter_of(const pin *self) { return (splitter *)self->owner; }

/* ---- the file ---- */

/* Hands over the part of the file the host waits for, if it waits for one. */
static BOOL feed(splitter *self)
{
	RavenMediaRange range;
	if (!RavenMediaWanted(self->media, &range))
		return FALSE;
	if (range.length > LONGEST_READ)
		range.length = LONGEST_READ;
	if ((LONGLONG)range.offset >= self->size)
		range.length = 0;
	else if ((LONGLONG)range.length > self->size - (LONGLONG)range.offset)
		range.length = (UINT32)(self->size - range.offset);
	if (range.length && FAILED(IAsyncReader_SyncRead(self->file, range.offset, range.length, self->buffer)))
		range.length = 0;
	return RavenMediaFeed(self->media, &range, self->buffer);
}

static DWORD WINAPI pump(void *argument)
{
	splitter *const self = argument;
	while (!self->leaving) {
		const BOOL fed = feed(self);
		EnterCriticalSection(&self->lock);
		++self->turn;
		LeaveCriticalSection(&self->lock);
		WakeAllConditionVariable(&self->changed);
		if (!fed)
			WaitForSingleObject(self->news, INFINITE);
	}
	return 0;
}

/* ---- the types of a stream ---- */

static const struct {
	DWORD format;
	const GUID *subtype;
	WORD bits;
	DWORD code;
} pictures[] = {
	{RAVEN_MEDIA_NV12, &MEDIASUBTYPE_NV12, 12, MAKEFOURCC('N', 'V', '1', '2')}, {RAVEN_MEDIA_YV12, &MEDIASUBTYPE_YV12, 12, MAKEFOURCC('Y', 'V', '1', '2')},
	{RAVEN_MEDIA_YUY2, &MEDIASUBTYPE_YUY2, 16, MAKEFOURCC('Y', 'U', 'Y', '2')}, {RAVEN_MEDIA_UYVY, &MEDIASUBTYPE_UYVY, 16, MAKEFOURCC('U', 'Y', 'V', 'Y')},
	{RAVEN_MEDIA_I420, &MEDIASUBTYPE_IYUV, 12, MAKEFOURCC('I', 'Y', 'U', 'V')}, {RAVEN_MEDIA_BGRX, &MEDIASUBTYPE_RGB32, 32, BI_RGB},
	{RAVEN_MEDIA_BGR, &MEDIASUBTYPE_RGB24, 24, BI_RGB}, {RAVEN_MEDIA_BGR16, &MEDIASUBTYPE_RGB565, 16, BI_BITFIELDS}
};

static int picture_index(const GUID *subtype)
{
	int index;
	for (index = 0; index < (int)ARRAYSIZE(pictures) && !same(pictures[index].subtype, subtype); ++index)
		;
	return index < (int)ARRAYSIZE(pictures) ? index : -1;
}

/* The distance between two lines, which are whole double words, and what the whole picture takes. */
static LONG stride_of(int index, UINT32 width) { return pictures[index].bits == 12 ? (width + 3) & ~3u : (width * pictures[index].bits + 31) / 32 * 4; }
static UINT32 picture_bytes(int index, UINT32 width, UINT32 height)
{
	const UINT32 plane = stride_of(index, width) * (pictures[index].bits == 12 ? (height + 1) & ~1u : height);
	return pictures[index].bits == 12 ? plane / 2 * 3 : plane;
}

static HRESULT video_type(const RavenMediaStreamAbout *about, int index, AM_MEDIA_TYPE *out)
{
	const SIZE_T size = sizeof(VIDEOINFOHEADER) + (pictures[index].code == BI_BITFIELDS ? 3 * sizeof(DWORD) : 0);
	VIDEOINFOHEADER *const info = CoTaskMemAlloc(size);
	if (!info)
		return E_OUTOFMEMORY;
	memset(info, 0, size);
	info->rcSource.right = info->rcTarget.right = about->width;
	info->rcSource.bottom = info->rcTarget.bottom = about->height;
	if (about->rate_numerator)
		info->AvgTimePerFrame = (REFERENCE_TIME)about->rate_denominator * 10000000 / about->rate_numerator;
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
	out->majortype = MEDIATYPE_Video;
	out->subtype = *pictures[index].subtype;
	out->bFixedSizeSamples = TRUE;
	out->lSampleSize = info->bmiHeader.biSizeImage;
	out->formattype = FORMAT_VideoInfo;
	out->cbFormat = (ULONG)size;
	out->pbFormat = (BYTE *)info;
	return S_OK;
}

static HRESULT audio_type(const RavenMediaStreamAbout *about, BOOL real, AM_MEDIA_TYPE *out)
{
	WAVEFORMATEX *const format = CoTaskMemAlloc(sizeof *format);
	if (!format)
		return E_OUTOFMEMORY;
	format->wFormatTag = real ? WAVE_FORMAT_IEEE_FLOAT : WAVE_FORMAT_PCM;
	format->nChannels = (WORD)about->channels;
	format->nSamplesPerSec = about->rate;
	format->wBitsPerSample = real ? 32 : about->format == RAVEN_MEDIA_PCM && about->bits ? (WORD)about->bits : 16;
	format->nBlockAlign = format->nChannels * format->wBitsPerSample / 8;
	format->nAvgBytesPerSec = format->nSamplesPerSec * format->nBlockAlign;
	format->cbSize = 0;
	out->majortype = MEDIATYPE_Audio;
	out->subtype = real ? MEDIASUBTYPE_IEEE_FLOAT : MEDIASUBTYPE_PCM;
	out->bFixedSizeSamples = TRUE;
	out->lSampleSize = format->nBlockAlign;
	out->formattype = FORMAT_WaveFormatEx;
	out->cbFormat = sizeof *format;
	out->pbFormat = (BYTE *)format;
	return S_OK;
}

static HRESULT output_offer(pin *self, ULONG index, AM_MEDIA_TYPE *out)
{
	const RavenMediaStreamAbout *const about = &((output *)self)->about;
	if (index >= (about->video ? ARRAYSIZE(pictures) : 2))
		return VFW_S_NO_MORE_ITEMS;
	return about->video ? video_type(about, index, out) : audio_type(about, index == 1, out);
}

static BOOL output_accepts(pin *self, const AM_MEDIA_TYPE *type)
{
	const RavenMediaStreamAbout *const about = &((output *)self)->about;
	if (about->video) {
		const BITMAPINFOHEADER *const picture = picture_of(type);
		return same(&type->majortype, &MEDIATYPE_Video) && picture_index(&type->subtype) >= 0 && picture && picture->biWidth == (LONG)about->width &&
			(picture->biHeight == (LONG)about->height || picture->biHeight == -(LONG)about->height);
	}
	if (same(&type->majortype, &MEDIATYPE_Audio) && same(&type->formattype, &FORMAT_WaveFormatEx) && type->cbFormat >= sizeof(PCMWAVEFORMAT)) {
		const WAVEFORMATEX *const format = (const WAVEFORMATEX *)type->pbFormat;
		const BOOL real = same(&type->subtype, &MEDIASUBTYPE_IEEE_FLOAT);
		return format->nChannels && format->nSamplesPerSec && (real ? format->wBitsPerSample == 32 : same(&type->subtype, &MEDIASUBTYPE_PCM));
	}
	return FALSE;
}
