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

/* Pictures that the file has as they are come first as they are. */
static int picture_offered(const RavenMediaStreamAbout *about, int index)
{
	int own = 0;
	while (own < (int)ARRAYSIZE(pictures) && pictures[own].format != about->format)
		++own;
	if (own == (int)ARRAYSIZE(pictures) || index > own)
		return index;
	return index ? index - 1 : own;
}

static HRESULT output_offer(pin *self, ULONG index, AM_MEDIA_TYPE *out)
{
	const RavenMediaStreamAbout *const about = &((output *)self)->about;
	if (index >= (about->video ? ARRAYSIZE(pictures) : 2))
		return VFW_S_NO_MORE_ITEMS;
	return about->video ? video_type(about, picture_offered(about, (int)index), out) : audio_type(about, index == 1, out);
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

static void output_buffers(pin *self, ALLOCATOR_PROPERTIES *wanted)
{
	const BITMAPINFOHEADER *const picture = picture_of(&self->type);
	const LONG size = picture ? (LONG)picture_bytes(picture_index(&self->type.subtype), picture->biWidth, magnitude(picture->biHeight)) :
		(LONG)max(((const WAVEFORMATEX *)self->type.pbFormat)->nAvgBytesPerSec / 8, 4096);
	wanted->cbBuffer = max(wanted->cbBuffer, size);
	wanted->cBuffers = max(wanted->cBuffers, picture ? 2 : 4);
}

/* What the host is asked for: each stream as its pin is connected. */
static RavenMediaChoice choice_of(const output *stream)
{
	RavenMediaChoice choice = {0};
	const AM_MEDIA_TYPE *const type = &stream->pin.type;
	if (!stream->pin.peer)
		return choice;
	choice.kind = RAVEN_MEDIA_DECODED;
	if (stream->about.video)
		choice.format = pictures[picture_index(&type->subtype)].format;
	else {
		const WAVEFORMATEX *const format = (const WAVEFORMATEX *)type->pbFormat;
		choice.format = same(&type->subtype, &MEDIASUBTYPE_IEEE_FLOAT) ? RAVEN_MEDIA_FLOAT : RAVEN_MEDIA_PCM;
		choice.rate = format->nSamplesPerSec;
		choice.channels = format->nChannels;
		choice.bits = format->wBitsPerSample;
	}
	return choice;
}

/* ---- the streams ---- */

static BOOL grow(output *self, SIZE_T size)
{
	if (self->room >= size)
		return TRUE;
	LocalFree(self->bytes);
	self->bytes = LocalAlloc(LMEM_FIXED, size);
	self->room = self->bytes ? size : 0;
	return self->bytes != NULL;
}

/* The next sample of the stream, in `bytes`. S_FALSE after the last one; VFW_E_WRONG_STATE once the stream shall stop. */
static HRESULT take(splitter *self, output *stream, RavenMediaSampleAbout *about)
{
	HRESULT status = S_FALSE;
	DWORD state = RAVEN_MEDIA_ENDED;
	EnterCriticalSection(&self->lock);
	while (!self->leaving) {
		const ULONG seen = self->turn;
		LeaveCriticalSection(&self->lock);
		state = RavenMediaTake(self->media, stream->index, about, NULL, 0);
		EnterCriticalSection(&self->lock);
		if (state != RAVEN_MEDIA_WAITING)
			break;
		while (seen == self->turn && !self->leaving)
			SleepConditionVariableCS(&self->changed, &self->lock, INFINITE);
	}
	if (self->leaving)
		status = VFW_E_WRONG_STATE;
	LeaveCriticalSection(&self->lock);
	if (status != S_FALSE || state == RAVEN_MEDIA_ENDED)
		return status;
	if (state == RAVEN_MEDIA_FAILED)
		return VFW_E_INVALID_FILE_FORMAT;
	if (!grow(stream, about->size + 1))
		return E_OUTOFMEMORY;
	return RavenMediaTake(self->media, stream->index, about, stream->bytes, about->size ? about->size : 1) == RAVEN_MEDIA_READY ? S_OK : E_FAIL;
}

/* Pictures of colours start with their last line, unless the type says otherwise. */
static void copy_picture(const pin *self, const BYTE *from, BYTE *to, LONG size)
{
	const BITMAPINFOHEADER *const picture = picture_of(&self->type);
	const int index = picture_index(&self->type.subtype);
	const LONG stride = stride_of(index, picture->biWidth);
	LONG line;
	if (pictures[index].bits == 12 || picture->biHeight < 0 || same(&self->type.subtype, &MEDIASUBTYPE_YUY2) ||
		same(&self->type.subtype, &MEDIASUBTYPE_UYVY)) {
		memcpy(to, from, size);
		return;
	}
	for (line = 0; line < picture->biHeight && (line + 1) * stride <= size; ++line)
		memcpy(to + (picture->biHeight - 1 - line) * stride, from + line * stride, stride);
}

/* How much of a sample of sound lies before the place that was sought, in whole blocks. */
static DWORD early_bytes(const output *stream, const RavenMediaSampleAbout *about, const WAVEFORMATEX *format)
{
	const LONGLONG early = about->time >= 0 ? stream->pin.start - about->time : 0;
	const LONGLONG bytes = early > 0 ? early * format->nAvgBytesPerSec / 10000000 : 0;
	return (DWORD)min(bytes - bytes % format->nBlockAlign, about->size);
}

static HRESULT give(splitter *self, output *stream, const RavenMediaSampleAbout *about, BOOL broken)
{
	const WAVEFORMATEX *const format = stream->about.video ? NULL : (const WAVEFORMATEX *)stream->pin.type.pbFormat;
	DWORD sent = format ? early_bytes(stream, about, format) : 0;
	do {
		IMediaSample *sample;
		REFERENCE_TIME start, stop;
		BYTE *to;
		LONG size;
		HRESULT status = take_buffer(&stream->pin, &sample);
		if (FAILED(status))
			return status;
		IMediaSample_GetPointer(sample, &to);
		size = min(IMediaSample_GetSize(sample), (LONG)(about->size - sent));
		if (format)
			size -= size % format->nBlockAlign;
		if (format)
			memcpy(to, stream->bytes + sent, size);
		else
			copy_picture(&stream->pin, stream->bytes, to, size);
		IMediaSample_SetActualDataLength(sample, size);
		if (about->time >= 0) {
			const REFERENCE_TIME into = format ? (REFERENCE_TIME)sent * 10000000 / format->nAvgBytesPerSec : 0;
			const REFERENCE_TIME lasts = format ? (REFERENCE_TIME)size * 10000000 / format->nAvgBytesPerSec : about->duration;
			start = (REFERENCE_TIME)((about->time + into - stream->pin.start) / stream->pin.rate);
			stop = start + (REFERENCE_TIME)(lasts / stream->pin.rate);
			IMediaSample_SetTime(sample, &start, lasts >= 0 ? &stop : NULL);
		}
		IMediaSample_SetSyncPoint(sample, TRUE);
		IMediaSample_SetDiscontinuity(sample, broken);
		broken = FALSE;
		status = deliver(&stream->pin, sample);
		IMediaSample_Release(sample);
		if (status != S_OK)
			return status;
		sent = format && size ? sent + size : about->size;
	} while (sent < about->size);
	return S_OK;
}

static DWORD WINAPI stream(void *argument)
{
	output *const mine = argument;
	splitter *const self = splitter_of(&mine->pin);
	RavenMediaSampleAbout about;
	HRESULT status;
	BOOL first = TRUE, wanted = TRUE;
	CoInitializeEx(NULL, COINIT_MULTITHREADED);
	deliver_segment(&mine->pin, self->from, self->until, self->rate);
	while ((status = take(self, mine, &about)) == S_OK) {
		if (self->until > 0 && about.time >= self->until) {
			status = S_FALSE;
			break;
		}
		/* The file is read from the key picture before the place that was sought, and only what leads up to that place is dropped. */
		if (about.time >= 0 && about.duration > 0 && about.time + about.duration <= self->from)
			continue;
		/* A stream that nobody takes any more is still read, for the sake of the others. */
		if (wanted && (status = give(self, mine, &about, first || about.gap)) != S_OK) {
			if (self->leaving)
				break;
			wanted = FALSE;
			if (FAILED(status) && status != VFW_E_WRONG_STATE && status != VFW_E_NOT_COMMITTED && status != VFW_E_SAMPLE_REJECTED_EOS)
				tell_graph(&self->filter, EC_STREAM_ERROR_STOPPED, status, 0);
		}
		first = FALSE;
	}
	if (!self->leaving && FAILED(status) && wanted)
		tell_graph(&self->filter, EC_ERRORABORT, status, 0);
	if (!self->leaving && wanted)
		deliver_end(&mine->pin);
	CoUninitialize();
	return 0;
}

/* ---- running ---- */

static output *output_at(const splitter *self, ULONG index) { return (output *)self->filter.pins[index + 1]; }

static void halt(splitter *self)
{
	ULONG index;
	EnterCriticalSection(&self->lock);
	self->leaving = TRUE;
	LeaveCriticalSection(&self->lock);
	WakeAllConditionVariable(&self->changed);
	for (index = 0; index + 1 < self->filter.count; ++index) {
		output *const one = output_at(self, index);
		if (one->pin.allocator)
			IMemAllocator_Decommit(one->pin.allocator);
	}
	if (self->news)
		SetEvent(self->news);
	for (index = 0; index + 1 < self->filter.count; ++index) {
		output *const one = output_at(self, index);
		if (one->thread) {
			WaitForSingleObject(one->thread, INFINITE);
			CloseHandle(one->thread);
			one->thread = NULL;
		}
	}
	if (self->pump) {
		WaitForSingleObject(self->pump, INFINITE);
		CloseHandle(self->pump);
		self->pump = NULL;
	}
}

static HRESULT start(splitter *self)
{
	RavenMediaChoice choices[MOST_STREAMS] = {0};
	const INT64 from = self->from;
	const ULONG count = self->filter.count ? self->filter.count - 1 : 0;
	ULONG index;
	if (!self->media)
		return S_OK;
	for (index = 0; index < count; ++index)
		choices[index] = choice_of(output_at(self, index));
	if (!RavenMediaStart(self->media, &from, choices, count))
		return HRESULT_FROM_WIN32(GetLastError());
	self->leaving = FALSE;
	for (index = 0; index < count; ++index) {
		output *const one = output_at(self, index);
		if (!one->pin.peer)
			continue;
		if (one->pin.allocator)
			IMemAllocator_Commit(one->pin.allocator);
		one->thread = CreateThread(NULL, 0, stream, one, 0, NULL);
	}
	self->pump = CreateThread(NULL, 0, pump, self, 0, NULL);
	if (self->pump)
		return S_OK;
	halt(self);
	return E_OUTOFMEMORY;
}

static HRESULT splitter_pause(filter *self)
{
	splitter *const mine = (splitter *)self;
	HRESULT status;
	EnterCriticalSection(&mine->seeks);
	status = start(mine);
	LeaveCriticalSection(&mine->seeks);
	return status;
}

static HRESULT splitter_stop(filter *self)
{
	splitter *const mine = (splitter *)self;
	EnterCriticalSection(&mine->seeks);
	halt(mine);
	LeaveCriticalSection(&mine->seeks);
	return S_OK;
}

/* ---- seeking ---- */

static output *of_seeking(IMediaSeeking *self) { return CONTAINING_RECORD(self, output, seeking); }
static HRESULT WINAPI seeking_query(IMediaSeeking *self, REFIID iid, void **out) { return query_pin(&of_seeking(self)->pin, iid, out); }
static ULONG WINAPI seeking_reference(IMediaSeeking *self) { return reference_filter(of_seeking(self)->pin.owner); }
static ULONG WINAPI seeking_release(IMediaSeeking *self) { return release_filter(of_seeking(self)->pin.owner); }

static const DWORD abilities = AM_SEEKING_CanSeekAbsolute | AM_SEEKING_CanSeekForwards | AM_SEEKING_CanSeekBackwards | AM_SEEKING_CanGetStopPos |
	AM_SEEKING_CanGetDuration;

static HRESULT WINAPI seeking_abilities(IMediaSeeking *self, DWORD *out)
{
	(void)self;
	return out ? (*out = abilities, S_OK) : E_POINTER;
}

static HRESULT WINAPI seeking_check(IMediaSeeking *self, DWORD *asked)
{
	DWORD wanted;
	(void)self;
	if (!asked)
		return E_POINTER;
	wanted = *asked;
	*asked &= abilities;
	return !*asked ? E_FAIL : *asked == wanted ? S_OK : S_FALSE;
}

static HRESULT WINAPI seeking_supports(IMediaSeeking *self, const GUID *format)
{
	(void)self;
	return !format ? E_POINTER : same(format, &TIME_FORMAT_MEDIA_TIME) ? S_OK : S_FALSE;
}

static HRESULT WINAPI seeking_format(IMediaSeeking *self, GUID *out)
{
	(void)self;
	return out ? (*out = TIME_FORMAT_MEDIA_TIME, S_OK) : E_POINTER;
}

static HRESULT WINAPI seeking_set_format(IMediaSeeking *self, const GUID *format)
{
	return seeking_supports(self, format) == S_OK ? S_OK : E_INVALIDARG;
}

static HRESULT WINAPI seeking_duration(IMediaSeeking *self, LONGLONG *out)
{
	const splitter *const mine = splitter_of(&of_seeking(self)->pin);
	if (!out)
		return E_POINTER;
	*out = max(mine->duration, 0);
	return mine->duration < 0 ? VFW_S_ESTIMATED : S_OK;
}

static HRESULT WINAPI seeking_stop(IMediaSeeking *self, LONGLONG *out)
{
	return out ? (*out = splitter_of(&of_seeking(self)->pin)->until, S_OK) : E_POINTER;
}

/* The filter does not know which of its samples is shown. */
static HRESULT WINAPI seeking_current(IMediaSeeking *self, LONGLONG *out)
{
	return out ? (*out = splitter_of(&of_seeking(self)->pin)->from, S_OK) : E_POINTER;
}

static HRESULT WINAPI seeking_convert(IMediaSeeking *self, LONGLONG *to, const GUID *target, LONGLONG from, const GUID *source)
{
	(void)self;
	if (!to)
		return E_POINTER;
	if ((target && !same(target, &TIME_FORMAT_MEDIA_TIME)) || (source && !same(source, &TIME_FORMAT_MEDIA_TIME)))
		return E_INVALIDARG;
	*to = from;
	return S_OK;
}

static LONGLONG moved(LONGLONG old, const LONGLONG *given, DWORD how)
{
	const DWORD kind = given ? how & AM_SEEKING_PositioningBitsMask : AM_SEEKING_NoPositioning;
	return kind == AM_SEEKING_NoPositioning ? old : kind == AM_SEEKING_AbsolutePositioning ? *given : old + *given;
}

/* Every renderer passes a seek on; only the first stream that is shown moves the file, and the others hear that it was done. */
static BOOL leads(const output *self)
{
	const splitter *const mine = splitter_of(&self->pin);
	ULONG index;
	for (index = 0; index + 1 < mine->filter.count; ++index)
		if (output_at(mine, index)->pin.peer)
			return output_at(mine, index) == self;
	return TRUE;
}

static void flush_all(splitter *self, BOOL begins)
{
	ULONG index;
	for (index = 0; index + 1 < self->filter.count; ++index)
		deliver_flush(&output_at(self, index)->pin, begins);
}

static HRESULT move_to(splitter *self, LONGLONG from, LONGLONG until, double rate)
{
	const BOOL runs = self->filter.state != State_Stopped;
	HRESULT status = S_OK;
	EnterCriticalSection(&self->seeks);
	if (runs) {
		flush_all(self, TRUE);
		halt(self);
	}
	self->from = from;
	self->until = until;
	self->rate = rate;
	if (runs) {
		flush_all(self, FALSE);
		status = start(self);
	}
	LeaveCriticalSection(&self->seeks);
	return status;
}

static HRESULT WINAPI seeking_set(IMediaSeeking *self, LONGLONG *current, DWORD current_how, LONGLONG *stop, DWORD stop_how)
{
	output *const mine = of_seeking(self);
	splitter *const owner = splitter_of(&mine->pin);
	const LONGLONG from = moved(owner->from, current, current_how), until = moved((stop_how & AM_SEEKING_PositioningBitsMask) ==
		AM_SEEKING_IncrementalPositioning ? from : owner->until, stop, stop_how);
	HRESULT status = S_OK;
	if (from < 0)
		return E_INVALIDARG;
	if (leads(mine))
		status = move_to(owner, from, until, owner->rate);
	if (current && current_how & AM_SEEKING_ReturnTime)
		*current = from;
	if (stop && stop_how & AM_SEEKING_ReturnTime)
		*stop = until;
	return status;
}

static HRESULT WINAPI seeking_positions(IMediaSeeking *self, LONGLONG *current, LONGLONG *stop)
{
	const splitter *const mine = splitter_of(&of_seeking(self)->pin);
	if (current)
		*current = mine->from;
	if (stop)
		*stop = mine->until;
	return S_OK;
}

static HRESULT WINAPI seeking_available(IMediaSeeking *self, LONGLONG *earliest, LONGLONG *latest)
{
	if (earliest)
		*earliest = 0;
	if (latest)
		*latest = max(splitter_of(&of_seeking(self)->pin)->duration, 0);
	return S_OK;
}

static HRESULT WINAPI seeking_set_rate(IMediaSeeking *self, double rate)
{
	output *const mine = of_seeking(self);
	splitter *const owner = splitter_of(&mine->pin);
	if (rate <= 0)
		return rate ? VFW_E_UNSUPPORTED_AUDIO : E_INVALIDARG;
	return leads(mine) && rate != owner->rate ? move_to(owner, owner->from, owner->until, rate) : S_OK;
}

static HRESULT WINAPI seeking_rate(IMediaSeeking *self, double *out)
{
	return out ? (*out = splitter_of(&of_seeking(self)->pin)->rate, S_OK) : E_POINTER;
}

static HRESULT WINAPI seeking_preroll(IMediaSeeking *self, LONGLONG *out)
{
	(void)self;
	return out ? (*out = 0, S_OK) : E_POINTER;
}

static IMediaSeekingVtbl seeking_table = {seeking_query, seeking_reference, seeking_release, seeking_abilities, seeking_check, seeking_supports, seeking_format,
	seeking_format, seeking_supports, seeking_set_format, seeking_duration, seeking_stop, seeking_current, seeking_convert, seeking_set, seeking_positions,
	seeking_available, seeking_set_rate, seeking_rate, seeking_preroll};

static HRESULT output_query(pin *self, REFIID iid, void **out)
{
	if (!same(iid, &IID_IMediaSeeking))
		return E_NOINTERFACE;
	*out = &((output *)self)->seeking;
	reference_filter(self->owner);
	return S_OK;
}

static const pin_class output_class = {.accepts = output_accepts, .offer = output_offer, .buffers = output_buffers, .query = output_query};

/* ---- the input ---- */

static void close_file(splitter *self)
{
	ULONG index;
	halt(self);
	for (index = 0; index + 1 < self->filter.count; ++index) {
		output *const one = output_at(self, index);
		LocalFree(one->bytes);
		one->bytes = NULL;
		one->room = 0;
	}
	remove_pins(&self->filter, 1);
	if (self->media)
		RavenMediaClose(self->media);
	if (self->news)
		CloseHandle(self->news);
	if (self->file)
		IAsyncReader_Release(self->file);
	LocalFree(self->buffer);
	self->media = self->news = NULL;
	self->file = NULL;
	self->buffer = NULL;
}

/* Reads as much of the file as it takes to know its streams. */
static HRESULT describe(splitter *self)
{
	RavenMediaAbout about;
	DWORD state, index;
	while ((state = RavenMediaDescribe(self->media, &about)) == RAVEN_MEDIA_WAITING)
		if (!feed(self))
			WaitForSingleObject(self->news, INFINITE);
	if (state != RAVEN_MEDIA_READY || !about.stream_count || about.stream_count > MOST_STREAMS)
		return VFW_E_UNSUPPORTED_STREAM;
	self->duration = self->until = about.duration;
	self->from = 0;
	self->rate = 1.0;
	for (index = 0; index < about.stream_count; ++index) {
		WCHAR name[] = L"Stream 00";
		output *made;
		name[7] += index / 10;
		name[8] += index % 10;
		if (!(made = (output *)add_pin(&self->filter, sizeof *made, PINDIR_OUTPUT, name, &output_class)))
			return E_OUTOFMEMORY;
		made->seeking.lpVtbl = &seeking_table;
		made->index = index;
		if (!RavenMediaStream(self->media, index, &made->about, NULL, 0))
			return VFW_E_UNSUPPORTED_STREAM;
	}
	return S_OK;
}

static HRESULT input_joined(pin *self)
{
	splitter *const mine = splitter_of(self);
	LONGLONG available;
	UINT64 size;
	HRESULT status = IPin_QueryInterface(self->peer, &IID_IAsyncReader, (void **)&mine->file);
	if (FAILED(status))
		return VFW_E_NO_TRANSPORT;
	if (SUCCEEDED(status = IAsyncReader_Length(mine->file, &mine->size, &available))) {
		size = mine->size;
		mine->buffer = LocalAlloc(LMEM_FIXED, LONGEST_READ);
		mine->news = CreateEventW(NULL, FALSE, FALSE, NULL);
		if (!mine->buffer || !mine->news)
			status = E_OUTOFMEMORY;
		else if (!(mine->media = RavenMediaOpen(&size, mine->news)))
			status = VFW_E_UNSUPPORTED_STREAM;
		else
			status = describe(mine);
	}
	return status;
}

static void input_left(pin *self) { close_file(splitter_of(self)); }
static BOOL input_accepts(pin *self, const AM_MEDIA_TYPE *type) { return (void)self, same(&type->majortype, &MEDIATYPE_Stream); }

static HRESULT input_offer(pin *self, ULONG index, AM_MEDIA_TYPE *out)
{
	(void)self;
	if (index)
		return VFW_S_NO_MORE_ITEMS;
	out->majortype = MEDIATYPE_Stream;
	return S_OK;
}

static const pin_class input_class = {.accepts = input_accepts, .offer = input_offer, .joined = input_joined, .left = input_left};

/* ---- the filter ---- */

static void splitter_destroy(filter *self)
{
	splitter *const mine = (splitter *)self;
	close_file(mine);
	DeleteCriticalSection(&mine->lock);
	DeleteCriticalSection(&mine->seeks);
}

static const filter_class splitter_class = {.pause = splitter_pause, .stop = splitter_stop, .destroy = splitter_destroy};

HRESULT make_splitter(REFCLSID identity, IUnknown *outer, REFIID iid, void **out)
{
	splitter *const made = (splitter *)make_filter(sizeof *made, identity, outer, &splitter_class);
	if (!made)
		return E_OUTOFMEMORY;
	InitializeCriticalSection(&made->lock);
	InitializeCriticalSection(&made->seeks);
	InitializeConditionVariable(&made->changed);
	made->rate = 1.0;
	add_pin(&made->filter, sizeof(pin), PINDIR_INPUT, L"input pin", &input_class);
	return hand_over(&made->filter, iid, out);
}
