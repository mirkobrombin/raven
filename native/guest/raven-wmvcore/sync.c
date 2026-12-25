/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The reader that hands over one sample at a time, when the program asks for it. */
#include "wmvcore.h"

typedef struct {
	IWMSyncReader2 face;
	LONG references;
	CRITICAL_SECTION lock;
	film film;
} reader;

static HRESULT entered(reader *self)
{
	EnterCriticalSection(&self->lock);
	if (self->film.opened)
		return S_OK;
	LeaveCriticalSection(&self->lock);
	return NS_E_INVALID_REQUEST;
}
static HRESULT left(reader *self, HRESULT status)
{
	LeaveCriticalSection(&self->lock);
	return status;
}
/* Answers with what `action` says of the open file. */
#define WITH_FILM(action) \
	reader *const self = (reader *)face; \
	const HRESULT status = entered(self); \
	return FAILED(status) ? status : left(self, action)

static HRESULT WINAPI sync_query(IWMSyncReader2 *face, REFIID iid, void **out)
{
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IWMSyncReader) || same(iid, &IID_IWMSyncReader2) ? (void *)face : film_face(&((reader *)face)->film, iid);
	if (!*out)
		return E_NOINTERFACE;
	IWMSyncReader2_AddRef(face);
	return S_OK;
}
static ULONG WINAPI sync_reference(IWMSyncReader2 *face) { return (ULONG)InterlockedIncrement(&((reader *)face)->references); }
static ULONG WINAPI sync_release(IWMSyncReader2 *face)
{
	reader *const self = (reader *)face;
	const LONG count = InterlockedDecrement(&self->references);
	if (!count) {
		close_film(&self->film);
		DeleteCriticalSection(&self->lock);
		LocalFree(self);
	}
	return (ULONG)count;
}

static HRESULT open(reader *self, const WCHAR *name, IStream *from)
{
	EnterCriticalSection(&self->lock);
	return left(self, open_film(&self->film, name, from));
}
static HRESULT WINAPI sync_open(IWMSyncReader2 *face, const WCHAR *name) { return name ? open((reader *)face, name, NULL) : E_INVALIDARG; }
static HRESULT WINAPI sync_open_stream(IWMSyncReader2 *face, IStream *from) { return from ? open((reader *)face, NULL, from) : E_INVALIDARG; }
static HRESULT closed(film *self)
{
	close_film(self);
	return S_OK;
}
static HRESULT WINAPI sync_close(IWMSyncReader2 *face) { WITH_FILM(closed(&self->film)); }

static HRESULT range(film *self, QWORD from, LONGLONG duration)
{
	film_range(self, from, duration);
	return S_OK;
}
static HRESULT WINAPI sync_range(IWMSyncReader2 *face, QWORD from, LONGLONG duration) { WITH_FILM(range(&self->film, from, duration)); }

/* Frames are counted from 1, and only streams that say how many come in a second have them. */
static HRESULT frame_range(film *self, WORD number, QWORD frame, LONGLONG count, QWORD *from)
{
	const stream *const item = stream_numbered(self, number);
	QWORD rate, scale, start;
	if (!item)
		return NS_E_INVALID_REQUEST;
	if (!item->about.video || !item->about.rate_numerator)
		return NS_E_INVALID_REQUEST;
	if (!frame)
		return NS_E_INVALID_REQUEST;
	rate = item->about.rate_numerator;
	scale = (QWORD)item->about.rate_denominator * 10000000;
	start = (frame - 1) * scale / rate;
	film_range(self, start, count > 0 ? (LONGLONG)(count * scale / rate) : 0);
	if (from)
		*from = start;
	return S_OK;
}
static HRESULT WINAPI sync_frames(IWMSyncReader2 *face, WORD number, QWORD frame, LONGLONG count)
{
	WITH_FILM(frame_range(&self->film, number, frame, count, NULL));
}
static HRESULT WINAPI sync_frames_ex(IWMSyncReader2 *face, WORD number, QWORD frame, LONGLONG count, QWORD *from)
{
	WITH_FILM(frame_range(&self->film, number, frame, count, from));
}
static HRESULT WINAPI sync_timecodes(IWMSyncReader2 *face, WORD number, WMT_TIMECODE_EXTENSION_DATA *from, WMT_TIMECODE_EXTENSION_DATA *until)
{
	return NS_E_INVALID_REQUEST;
}

/* The program's allocator for the stream or for its output, when it has given one. */
static HRESULT buffer_for(void *context, stream *from, DWORD output, DWORD size, INSSBuffer **out)
{
	IWMReaderAllocatorEx *const allocator = from->allocators[from->compressed];
	const QWORD time = from->next.time > 0 ? from->next.time : 0, duration = from->next.duration > 0 ? from->next.duration : 0;
	if (!allocator)
		return make_buffer(size, out);
	return from->compressed ? IWMReaderAllocatorEx_AllocateForStreamEx(allocator, from->number, size, out, 0, time, duration, NULL) :
		IWMReaderAllocatorEx_AllocateForOutputEx(allocator, output, size, out, 0, time, duration, NULL);
}

static HRESULT next_sample(film *self, WORD number, INSSBuffer **buffer, QWORD *time, QWORD *duration, DWORD *flags, DWORD *output, WORD *stream_number)
{
	stream *from = number ? stream_numbered(self, number) : NULL;
	sample taken;
	HRESULT status;
	if (number && (!from || from->selection == WMT_OFF))
		return NS_E_INVALID_REQUEST;
	if (FAILED(status = film_next(self, number, NULL, &from)) || FAILED(status = film_take(self, from, buffer_for, NULL, &taken)))
		return status;
	*buffer = taken.buffer;
	*time = taken.time;
	*duration = taken.duration;
	*flags = taken.flags;
	if (output)
		*output = taken.output;
	if (stream_number)
		*stream_number = from->number;
	return S_OK;
}
static HRESULT WINAPI sync_next(IWMSyncReader2 *face, WORD number, INSSBuffer **buffer, QWORD *time, QWORD *duration, DWORD *flags, DWORD *output,
	WORD *stream_number)
{
	if (!buffer || !time || !duration || !flags || (!number && !output && !stream_number))
		return E_INVALIDARG;
	*buffer = NULL;
	{
		WITH_FILM(next_sample(&self->film, number, buffer, time, duration, flags, output, stream_number));
	}
}

static HRESULT WINAPI sync_select(IWMSyncReader2 *face, WORD count, WORD *numbers, WMT_STREAM_SELECTION *selections)
{
	WITH_FILM(film_select(&self->film, count, numbers, selections));
}
static HRESULT WINAPI sync_selected(IWMSyncReader2 *face, WORD number, WMT_STREAM_SELECTION *out) { WITH_FILM(film_selected(&self->film, number, out)); }

static HRESULT set_compressed(film *self, WORD number, BOOL compressed)
{
	stream *const item = stream_numbered(self, number);
	if (!item)
		return NS_E_INVALID_REQUEST;
	if (item->compressed != !!compressed)
		self->running = FALSE;
	item->compressed = !!compressed;
	return S_OK;
}
static HRESULT WINAPI sync_set_compressed(IWMSyncReader2 *face, WORD number, WINBOOL compressed) { WITH_FILM(set_compressed(&self->film, number, compressed)); }
static HRESULT is_compressed(film *self, WORD number, WINBOOL *out)
{
	const stream *const item = stream_numbered(self, number);
	if (!item || !out)
		return item ? E_INVALIDARG : NS_E_INVALID_REQUEST;
	*out = item->compressed;
	return S_OK;
}
static HRESULT WINAPI sync_compressed(IWMSyncReader2 *face, WORD number, WINBOOL *out) { WITH_FILM(is_compressed(&self->film, number, out)); }

static HRESULT WINAPI sync_setting(IWMSyncReader2 *face, DWORD number, const WCHAR *name, WMT_ATTR_DATATYPE *type, BYTE *value, WORD *length)
{
	WITH_FILM(film_setting(&self->film, number, name, type, value, length));
}
static HRESULT WINAPI sync_set_setting(IWMSyncReader2 *face, DWORD number, const WCHAR *name, WMT_ATTR_DATATYPE type, const BYTE *value, WORD length)
{
	WITH_FILM(film_set_setting(&self->film, number, name, type, value, length));
}

static HRESULT output_count(film *self, DWORD *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = self->count;
	return S_OK;
}
static HRESULT WINAPI sync_outputs(IWMSyncReader2 *face, DWORD *out) { WITH_FILM(output_count(&self->film, out)); }
static HRESULT WINAPI sync_output(IWMSyncReader2 *face, DWORD number, IWMOutputMediaProps **out) { WITH_FILM(film_output(&self->film, number, out)); }
static HRESULT WINAPI sync_set_output(IWMSyncReader2 *face, DWORD number, IWMOutputMediaProps *properties)
{
	WITH_FILM(film_set_output(&self->film, number, properties));
}
static HRESULT WINAPI sync_formats(IWMSyncReader2 *face, DWORD number, DWORD *count) { WITH_FILM(film_output_formats(&self->film, number, count)); }
static HRESULT WINAPI sync_format(IWMSyncReader2 *face, DWORD number, DWORD format, IWMOutputMediaProps **out)
{
	WITH_FILM(film_output_format(&self->film, number, format, out));
}

static HRESULT output_of(film *self, WORD number, DWORD *out)
{
	const stream *const item = stream_numbered(self, number);
	if (!item || !out)
		return item ? E_INVALIDARG : NS_E_INVALID_REQUEST;
	*out = (DWORD)(item - self->streams);
	return S_OK;
}
static HRESULT WINAPI sync_output_of(IWMSyncReader2 *face, WORD number, DWORD *out) { WITH_FILM(output_of(&self->film, number, out)); }
static HRESULT stream_of(film *self, DWORD number, WORD *out)
{
	const stream *const item = output_numbered(self, number);
	if (!item || !out)
		return E_INVALIDARG;
	*out = item->number;
	return S_OK;
}
static HRESULT WINAPI sync_stream_of(IWMSyncReader2 *face, DWORD number, WORD *out) { WITH_FILM(stream_of(&self->film, number, out)); }

static HRESULT most(const stream *item, BOOL stored, DWORD *out)
{
	if (!item || !out)
		return E_INVALIDARG;
	*out = stored && item->about.video ? item->about.width * item->about.height * 3 / 2 : largest_sample(item->output);
	return S_OK;
}
static HRESULT WINAPI sync_most(IWMSyncReader2 *face, DWORD number, DWORD *out) { WITH_FILM(most(output_numbered(&self->film, number), FALSE, out)); }
static HRESULT WINAPI sync_most_stored(IWMSyncReader2 *face, WORD number, DWORD *out) { WITH_FILM(most(stream_numbered(&self->film, number), TRUE, out)); }

static HRESULT set_allocator(stream *item, BOOL stored, IWMReaderAllocatorEx *allocator)
{
	if (!item)
		return E_INVALIDARG;
	if (allocator)
		IWMReaderAllocatorEx_AddRef(allocator);
	if (item->allocators[stored])
		IWMReaderAllocatorEx_Release(item->allocators[stored]);
	item->allocators[stored] = allocator;
	return S_OK;
}
static HRESULT give_allocator(const stream *item, BOOL stored, IWMReaderAllocatorEx **out)
{
	if (!item || !out)
		return E_INVALIDARG;
	if ((*out = item->allocators[stored]))
		IWMReaderAllocatorEx_AddRef(*out);
	return S_OK;
}
static HRESULT WINAPI sync_set_allocator(IWMSyncReader2 *face, DWORD number, IWMReaderAllocatorEx *allocator)
{
	WITH_FILM(set_allocator(output_numbered(&self->film, number), FALSE, allocator));
}
static HRESULT WINAPI sync_allocator(IWMSyncReader2 *face, DWORD number, IWMReaderAllocatorEx **out)
{
	WITH_FILM(give_allocator(output_numbered(&self->film, number), FALSE, out));
}
static HRESULT WINAPI sync_set_stored_allocator(IWMSyncReader2 *face, DWORD number, IWMReaderAllocatorEx *allocator)
{
	WITH_FILM(set_allocator(stream_numbered(&self->film, (WORD)number), TRUE, allocator));
}
static HRESULT WINAPI sync_stored_allocator(IWMSyncReader2 *face, DWORD number, IWMReaderAllocatorEx **out)
{
	WITH_FILM(give_allocator(stream_numbered(&self->film, (WORD)number), TRUE, out));
}

static const IWMSyncReader2Vtbl sync_table = {sync_query, sync_reference, sync_release, sync_open, sync_close, sync_range, sync_frames, sync_next, sync_select,
	sync_selected, sync_set_compressed, sync_compressed, sync_setting, sync_set_setting, sync_outputs, sync_output, sync_set_output, sync_formats, sync_format,
	sync_output_of, sync_stream_of, sync_most, sync_most_stored, sync_open_stream, sync_timecodes, sync_frames_ex, sync_set_allocator, sync_allocator,
	sync_set_stored_allocator, sync_stored_allocator};

HRESULT make_sync_reader(IWMSyncReader **out)
{
	reader *const self = LocalAlloc(LPTR, sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	self->face.lpVtbl = (IWMSyncReader2Vtbl *)&sync_table;
	self->references = 1;
	InitializeCriticalSection(&self->lock);
	begin_film(&self->film, (IUnknown *)&self->face);
	*out = (IWMSyncReader *)&self->face;
	return S_OK;
}
