/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* An open file: its bytes go to the host, and the streams it holds come back stored or decoded. */
#include "wmvcore.h"

enum { LONGEST_READ = 1 << 20 };

DWORD read_source(const source *self, UINT64 offset, void *bytes, DWORD size)
{
	DWORD done = 0;
	if (offset >= self->size)
		return 0;
	size = (DWORD)min(size, self->size - offset);
	if (self->stream) {
		LARGE_INTEGER place;
		place.QuadPart = offset;
		if (FAILED(IStream_Seek(self->stream, place, STREAM_SEEK_SET, NULL)) || FAILED(IStream_Read(self->stream, bytes, size, &done)))
			return 0;
	} else {
		OVERLAPPED place = {0};
		place.Offset = (DWORD)offset;
		place.OffsetHigh = (DWORD)(offset >> 32);
		if (!ReadFile(self->file, bytes, size, &done, &place))
			return 0;
	}
	return done;
}

/* A name with a scheme is fetched as a whole before it is read. Few programs need the library for that, so it is only loaded here. */
static HRESULT fetch(const WCHAR *address, IStream **out)
{
	typedef HRESULT (WINAPI *opener)(IUnknown *, const WCHAR *, IStream **, DWORD, void *);
	const HMODULE library = LoadLibraryW(L"urlmon.dll");
	const opener open = library ? (opener)(void *)GetProcAddress(library, "URLOpenBlockingStreamW") : NULL;
	return open ? open(NULL, address, out, 0, NULL) : E_FAIL;
}

static BOOL has_scheme(const WCHAR *name)
{
	static const WCHAR *const schemes[] = {L"http://", L"https://", L"ftp://"};
	int index;
	for (index = 0; index < ARRAYSIZE(schemes); ++index) {
		const int length = lstrlenW(schemes[index]);
		if (CompareStringOrdinal(name, min(length, lstrlenW(name)), schemes[index], length, TRUE) == CSTR_EQUAL)
			return TRUE;
	}
	return FALSE;
}

static HRESULT open_source(source *self, const WCHAR *name, IStream *from)
{
	LARGE_INTEGER size;
	STATSTG about;
	HRESULT status;
	if (!from && has_scheme(name)) {
		if (FAILED(status = fetch(name, &self->stream)))
			return status;
	} else if (from) {
		self->stream = from;
		IStream_AddRef(from);
	}
	if (self->stream) {
		if (FAILED(status = IStream_Stat(self->stream, &about, STATFLAG_NONAME)))
			return status;
		self->size = about.cbSize.QuadPart;
		return S_OK;
	}
	if (CompareStringOrdinal(name, min(7, lstrlenW(name)), L"file://", 7, TRUE) == CSTR_EQUAL)
		for (name += 7; *name == '/'; ++name)
			;
	self->file = CreateFileW(name, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
	if (self->file == INVALID_HANDLE_VALUE) {
		const DWORD error = GetLastError();
		self->file = NULL;
		return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? NS_E_FILE_NOT_FOUND : HRESULT_FROM_WIN32(error);
	}
	if (!GetFileSizeEx(self->file, &size))
		return HRESULT_FROM_WIN32(GetLastError());
	self->size = size.QuadPart;
	return S_OK;
}

/* Hands over the part of the file the host waits for, if it waits for one. */
static BOOL feed(film *self)
{
	RavenMediaRange range;
	if (!RavenMediaWanted(self->media, &range))
		return FALSE;
	range.length = read_source(&self->source, range.offset, self->buffer, min(range.length, LONGEST_READ));
	return RavenMediaFeed(self->media, &range, self->buffer);
}

/* Until the host has something new to say, or the program wants its reading to end. */
static BOOL wait_for_news(film *self, const HANDLE *stop)
{
	const HANDLE both[2] = {self->news, stop ? *stop : NULL};
	return feed(self) || WaitForMultipleObjects(stop ? 2 : 1, both, FALSE, INFINITE) == WAIT_OBJECT_0;
}

/* ---- opening ---- */

static HRESULT flag(film *self, const WCHAR *name, BOOL value) { return keep_attribute(&self->header, 0, name, WMT_TYPE_BOOL, &value, sizeof value); }

/* What Windows tells of every file besides what its header says. */
static void tell_more(film *self)
{
	DWORD bits = 0, index;
	BOOL sound = FALSE, picture = FALSE;
	for (index = 0; index < self->count; ++index) {
		const stream *const item = &self->streams[index];
		const header_stream *const known = index < self->header.stream_count && self->header.streams[index].bits_per_second ? &self->header.streams[index] : NULL;
		bits += known ? known->bits_per_second : item->about.bits_per_second;
		if (item->about.video)
			picture = TRUE;
		else
			sound = TRUE;
	}
	keep_attribute(&self->header, 0, L"Duration", WMT_TYPE_QWORD, &self->duration, sizeof self->duration);
	keep_attribute(&self->header, 0, L"Bitrate", WMT_TYPE_DWORD, &bits, sizeof bits);
	flag(self, L"Seekable", self->duration != 0);
	flag(self, L"Stridable", self->duration != 0 && picture);
	flag(self, L"Broadcast", FALSE);
	flag(self, L"Is_Protected", self->header.protected_content);
	flag(self, L"Is_Trusted", FALSE);
	flag(self, L"HasAudio", sound);
	flag(self, L"HasImage", FALSE);
	flag(self, L"HasScript", self->header.script_count != 0);
	flag(self, L"HasVideo", picture);
	keep_attribute(&self->header, 0, L"CurrentBitrate", WMT_TYPE_DWORD, &bits, sizeof bits);
	keep_attribute(&self->header, 0, L"OptimalBitrate", WMT_TYPE_DWORD, &bits, sizeof bits);
	keep_attribute(&self->header, 0, L"FileSize", WMT_TYPE_QWORD, &self->source.size, sizeof self->source.size);
}

/* The host counts the streams it can read in their order in the file; the header also has those it cannot. */
static const header_stream *stream_in_header(const film *self, DWORD index)
{
	DWORD same_kind = 0, at;
	for (at = 0; at < index; ++at)
		same_kind += !self->streams[at].about.video == !self->streams[index].about.video;
	for (at = 0; at < self->header.stream_count; ++at)
		if (!self->header.streams[at].video == !self->streams[index].about.video && !same_kind--)
			return &self->header.streams[at];
	return NULL;
}

static HRESULT describe_stream(film *self, DWORD index)
{
	stream *const item = &self->streams[index];
	const header_stream *known;
	if (!RavenMediaStream(self->media, index, &item->about, NULL, 0))
		return NS_E_INVALID_INPUT_FORMAT;
	known = stream_in_header(self, index);
	item->number = known ? known->number : (WORD)(index + 1);
	item->selection = WMT_ON;
	item->stored = stored_type(&item->about, known);
	item->output = first_type(&item->about);
	if (!item->stored || !item->output)
		return E_OUTOFMEMORY;
	return add_stream(&self->profile, item->number, item->stored, known && known->bits_per_second ? known->bits_per_second : item->about.bits_per_second);
}

static HRESULT open_media(film *self)
{
	RavenMediaAbout about;
	HRESULT status = S_OK;
	DWORD state, index;
	self->news = CreateEventW(NULL, FALSE, FALSE, NULL);
	self->buffer = LocalAlloc(LMEM_FIXED, LONGEST_READ);
	if (!self->news || !self->buffer)
		return E_OUTOFMEMORY;
	if (!(self->media = RavenMediaOpen(&self->source.size, self->news)))
		return E_FAIL;
	while ((state = RavenMediaDescribe(self->media, &about)) == RAVEN_MEDIA_WAITING)
		if (!wait_for_news(self, NULL))
			return E_FAIL;
	if (state != RAVEN_MEDIA_READY || !about.stream_count)
		return NS_E_INVALID_INPUT_FORMAT;
	self->duration = about.duration > 0 ? about.duration : self->header.duration;
	self->streams = LocalAlloc(LPTR, min(about.stream_count, MOST_STREAMS) * sizeof *self->streams);
	if (!self->streams)
		return E_OUTOFMEMORY;
	self->count = min(about.stream_count, MOST_STREAMS);
	for (index = 0; index < self->count && SUCCEEDED(status); ++index)
		status = describe_stream(self, index);
	return status;
}

/* The one kind of file besides ASF that this library reads is MP3. */
static BOOL reads_kind(const film *self)
{
	return self->header.found || (self->count == 1 && self->streams->about.format == RAVEN_MEDIA_MP3);
}

HRESULT open_film(film *self, const WCHAR *name, IStream *from)
{
	HRESULT status;
	if (self->opened)
		return NS_E_INVALID_REQUEST;
	if (!name && !from)
		return E_INVALIDARG;
	if (SUCCEEDED(status = open_source(&self->source, name, from))) {
		read_header(&self->header, &self->source);
		status = self->header.protected_content ? NS_E_LICENSE_REQUIRED : open_media(self);
		if (SUCCEEDED(status) && !reads_kind(self))
			status = NS_E_INVALID_INPUT_FORMAT;
	}
	if (FAILED(status)) {
		close_film(self);
		return status;
	}
	tell_more(self);
	self->opened = TRUE;
	self->until = ~(QWORD)0;
	return S_OK;
}

void close_film(film *self)
{
	DWORD index, kind;
	if (self->media)
		RavenMediaClose(self->media);
	if (self->news)
		CloseHandle(self->news);
	if (self->source.file)
		CloseHandle(self->source.file);
	if (self->source.stream)
		IStream_Release(self->source.stream);
	LocalFree(self->buffer);
	for (index = 0; index < self->count; ++index) {
		clear_type(self->streams[index].stored);
		clear_type(self->streams[index].output);
		for (kind = 0; kind < 2; ++kind)
			if (self->streams[index].allocators[kind])
				IWMReaderAllocatorEx_Release(self->streams[index].allocators[kind]);
	}
	LocalFree(self->streams);
	free_header(&self->header);
	empty_profile(&self->profile);
	memset(&self->source, 0, sizeof self->source);
	self->media = self->news = NULL;
	self->buffer = NULL;
	self->streams = NULL;
	self->count = 0;
	self->opened = self->running = FALSE;
	self->from = self->duration = 0;
}

void begin_film(film *self, IUnknown *outer)
{
	self->outer = outer;
	self->header_face.lpVtbl = (IWMHeaderInfo3Vtbl *)&header_table;
	self->language_face.lpVtbl = (IWMLanguageListVtbl *)&language_table;
	self->packet_face.lpVtbl = (IWMPacketSize2Vtbl *)&packet_table;
	self->timecode_face.lpVtbl = (IWMReaderTimecodeVtbl *)&timecode_table;
	begin_profile(&self->profile, outer);
}

void *film_face(film *self, REFIID iid)
{
	return same(iid, &IID_IWMHeaderInfo) || same(iid, &IID_IWMHeaderInfo2) || same(iid, &IID_IWMHeaderInfo3) ? (void *)&self->header_face :
		same(iid, &IID_IWMProfile) || same(iid, &IID_IWMProfile2) || same(iid, &IID_IWMProfile3) ? (void *)&self->profile.face :
		same(iid, &IID_IWMLanguageList) ? (void *)&self->language_face :
		same(iid, &IID_IWMPacketSize) || same(iid, &IID_IWMPacketSize2) ? (void *)&self->packet_face :
		same(iid, &IID_IWMReaderTimecode) ? (void *)&self->timecode_face : NULL;
}

/* ---- reading ---- */

stream *stream_numbered(film *self, WORD number)
{
	DWORD index;
	for (index = 0; index < self->count; ++index)
		if (self->streams[index].number == number)
			return &self->streams[index];
	return NULL;
}
stream *output_numbered(film *self, DWORD number) { return number < self->count ? &self->streams[number] : NULL; }

/* The host starts over at the next reading. */
static void start_over(film *self) { self->running = FALSE; }

void film_range(film *self, QWORD from, LONGLONG duration)
{
	self->from = from;
	self->until = duration > 0 ? from + duration : ~(QWORD)0;
	start_over(self);
}

static HRESULT start(film *self)
{
	const INT64 time = (INT64)self->from;
	RavenMediaChoice choices[MOST_STREAMS] = {{0}};
	DWORD index;
	for (index = 0; index < self->count; ++index) {
		stream *const item = &self->streams[index];
		item->waits = FALSE;
		item->ended = item->selection == WMT_OFF;
		if (item->ended)
			continue;
		if (item->compressed)
			choices[index].kind = RAVEN_MEDIA_STORED;
		else if (!choose_type(&item->about, item->output, &choices[index]))
			return NS_E_INVALID_OUTPUT_FORMAT;
	}
	if (!RavenMediaStart(self->media, &time, choices, self->count))
		return E_FAIL;
	self->running = TRUE;
	return S_OK;
}

/* Looks at the next sample of a stream without taking it. A decoded one that ends before the place that was sought only leads up to it. */
static HRESULT look(film *self, stream *item)
{
	const DWORD index = (DWORD)(item - self->streams), state = RavenMediaTake(self->media, index, &item->next, NULL, 0);
	if (state == RAVEN_MEDIA_FAILED)
		return NS_E_INVALID_DATA;
	item->ended = state == RAVEN_MEDIA_ENDED || (state == RAVEN_MEDIA_READY && item->next.time >= 0 && (QWORD)item->next.time >= self->until);
	item->waits = state == RAVEN_MEDIA_READY && !item->ended;
	return item->waits || item->ended ? S_OK : S_FALSE;
}

/* S_FALSE while some stream may still have an earlier sample. */
static HRESULT first_of_all(film *self, stream **out)
{
	HRESULT status = S_OK;
	DWORD index;
	*out = NULL;
	for (index = 0; index < self->count; ++index) {
		stream *const item = &self->streams[index];
		if (!item->ended && !item->waits) {
			const HRESULT seen = look(self, item);
			if (FAILED(seen))
				return seen;
			if (seen == S_FALSE)
				status = S_FALSE;
		}
		if (item->waits && (!*out || item->next.time < (*out)->next.time))
			*out = item;
	}
	return status;
}

HRESULT film_next(film *self, WORD number, const HANDLE *stop, stream **out)
{
	stream *const wanted = number ? stream_numbered(self, number) : NULL;
	HRESULT status = self->running ? S_OK : start(self);
	if (FAILED(status))
		return status;
	for (;;) {
		if (wanted) {
			status = wanted->ended || wanted->waits ? S_OK : look(self, wanted);
			*out = wanted->waits ? wanted : NULL;
		} else
			status = first_of_all(self, out);
		if (status != S_FALSE)
			return FAILED(status) ? status : *out ? S_OK : NS_E_NO_MORE_SAMPLES;
		if (!wait_for_news(self, stop))
			return E_ABORT;
	}
}

HRESULT film_take(film *self, stream *from, buffer_maker maker, void *context, sample *out)
{
	const RavenMediaSampleAbout about = from->next;
	const DWORD index = (DWORD)(from - self->streams);
	RavenMediaSampleAbout taken;
	BYTE *const bytes = LocalAlloc(LMEM_FIXED, about.size + 1), *to;
	DWORD room = 0;
	HRESULT status;
	if (!bytes)
		return E_OUTOFMEMORY;
	if (RavenMediaTake(self->media, index, &taken, bytes, about.size ? about.size : 1) != RAVEN_MEDIA_READY) {
		LocalFree(bytes);
		return E_FAIL;
	}
	from->waits = FALSE;
	memset(out, 0, sizeof *out);
	out->stream = from;
	out->output = index;
	out->time = about.time > 0 ? about.time : 0;
	out->duration = about.duration > 0 ? about.duration : 0;
	out->flags = (about.key || !from->compressed ? WM_SF_CLEANPOINT : 0) | (about.gap ? WM_SF_DISCONTINUITY : 0);
	self->from = out->time;
	++from->frame;
	status = maker(context, from, index, about.size, &out->buffer);
	if (SUCCEEDED(status) && SUCCEEDED(status = INSSBuffer_GetMaxLength(out->buffer, &room)))
		status = room < about.size ? NS_E_SDK_BUFFERTOOSMALL : INSSBuffer_GetBuffer(out->buffer, &to);
	if (SUCCEEDED(status)) {
		if (from->compressed)
			memcpy(to, bytes, about.size);
		else
			copy_sample(from->output, bytes, to, about.size);
		status = INSSBuffer_SetLength(out->buffer, about.size);
	}
	if (FAILED(status) && out->buffer) {
		INSSBuffer_Release(out->buffer);
		out->buffer = NULL;
	}
	LocalFree(bytes);
	return status;
}

/* ---- what comes out ---- */

HRESULT film_output(film *self, DWORD number, IWMOutputMediaProps **out)
{
	stream *const item = output_numbered(self, number);
	return !item || !out ? E_INVALIDARG : make_properties(item->output, out);
}

/* The type of `properties`, once it is one the stream can be decoded into. */
static HRESULT accepted_type(const stream *item, IWMOutputMediaProps *properties, WM_MEDIA_TYPE **out)
{
	RavenMediaChoice choice;
	WM_MEDIA_TYPE *type;
	DWORD size = 0;
	HRESULT status;
	if (!item || !properties)
		return E_INVALIDARG;
	if (FAILED(status = IWMOutputMediaProps_GetMediaType(properties, NULL, &size)))
		return status;
	if (!(type = LocalAlloc(LPTR, size)))
		return E_OUTOFMEMORY;
	if (SUCCEEDED(status = IWMOutputMediaProps_GetMediaType(properties, type, &size))) {
		if (!same(&type->majortype, item->about.video ? &MEDIATYPE_Video : &MEDIATYPE_Audio))
			status = NS_E_INCOMPATIBLE_FORMAT;
		else if (!choose_type(&item->about, type, &choice))
			status = item->about.video ? NS_E_INVALID_OUTPUT_FORMAT : NS_E_AUDIO_CODEC_NOT_INSTALLED;
	}
	if (FAILED(status))
		clear_type(type);
	else
		*out = type;
	return status;
}

HRESULT film_set_output(film *self, DWORD number, IWMOutputMediaProps *properties)
{
	stream *const item = output_numbered(self, number);
	WM_MEDIA_TYPE *type;
	const HRESULT status = accepted_type(item, properties, &type);
	if (SUCCEEDED(status)) {
		clear_type(item->output);
		item->output = type;
		start_over(self);
	}
	return status;
}

HRESULT film_accepts(film *self, DWORD number, IWMOutputMediaProps *properties)
{
	WM_MEDIA_TYPE *type;
	const HRESULT status = accepted_type(output_numbered(self, number), properties, &type);
	if (SUCCEEDED(status))
		clear_type(type);
	return status;
}

HRESULT film_output_formats(film *self, DWORD number, DWORD *count)
{
	stream *const item = output_numbered(self, number);
	if (!item || !count)
		return E_INVALIDARG;
	*count = decoded_count(&item->about);
	return S_OK;
}

HRESULT film_output_format(film *self, DWORD number, DWORD format, IWMOutputMediaProps **out)
{
	stream *const item = output_numbered(self, number);
	WM_MEDIA_TYPE *type;
	HRESULT status;
	if (!item || !out)
		return E_INVALIDARG;
	if (format >= decoded_count(&item->about))
		return NS_E_INVALID_OUTPUT_FORMAT;
	type = decoded_type(&item->about, format);
	status = make_properties(type, out);
	clear_type(type);
	return status;
}

HRESULT film_select(film *self, WORD count, const WORD *numbers, const WMT_STREAM_SELECTION *selections)
{
	WORD index;
	if (!count || !numbers || !selections)
		return E_INVALIDARG;
	for (index = 0; index < count; ++index)
		if (!stream_numbered(self, numbers[index]))
			return NS_E_INVALID_REQUEST;
	for (index = 0; index < count; ++index)
		stream_numbered(self, numbers[index])->selection = selections[index];
	start_over(self);
	return S_OK;
}

HRESULT film_selected(film *self, WORD number, WMT_STREAM_SELECTION *out)
{
	stream *const item = stream_numbered(self, number);
	if (!item || !out)
		return item ? E_INVALIDARG : NS_E_INVALID_REQUEST;
	*out = item->selection;
	return S_OK;
}

/* The settings that say how a stream is decoded or delivered; each one here has the value it starts with, and keeps it. */
static const struct {
	const WCHAR *name;
	WMT_ATTR_DATATYPE type;
	DWORD value;
} settings[] = {
	{L"AllowInterlacedOutput", WMT_TYPE_BOOL, FALSE}, {L"DedicatedDeliveryThread", WMT_TYPE_BOOL, FALSE}, {L"DeliverOnReceive", WMT_TYPE_BOOL, FALSE},
	{L"EarlyDataDelivery", WMT_TYPE_DWORD, 0}, {L"EnableFrameInterpolation", WMT_TYPE_BOOL, FALSE}, {L"DynamicRangeControl", WMT_TYPE_DWORD, 0},
	{L"JustInTimeDecode", WMT_TYPE_BOOL, FALSE}, {L"NeedsPreviousSample", WMT_TYPE_BOOL, FALSE}, {L"SingleOutputBuffer", WMT_TYPE_BOOL, FALSE},
	{L"SoftwareScaling", WMT_TYPE_BOOL, TRUE}, {L"ScrambledAudio", WMT_TYPE_BOOL, FALSE}, {L"VideoSampleDurations", WMT_TYPE_BOOL, FALSE},
	{L"EnableDiscreteOutput", WMT_TYPE_BOOL, FALSE}, {L"SpeakerConfig", WMT_TYPE_DWORD, 0}, {L"StreamLanguage", WMT_TYPE_WORD, 0}
};

static int setting_index(const WCHAR *name)
{
	int index;
	for (index = 0; index < ARRAYSIZE(settings) && lstrcmpiW(settings[index].name, name); ++index)
		;
	return index;
}

HRESULT film_setting(film *self, DWORD number, const WCHAR *name, WMT_ATTR_DATATYPE *type, BYTE *value, WORD *length)
{
	const int index = name ? setting_index(name) : 0;
	WORD room, size;
	if (!output_numbered(self, number) || !name || !type || !length)
		return E_INVALIDARG;
	if (index == ARRAYSIZE(settings))
		return NS_E_UNSUPPORTED_PROPERTY;
	room = *length;
	size = settings[index].type == WMT_TYPE_WORD ? sizeof(WORD) : sizeof(DWORD);
	*type = settings[index].type;
	*length = size;
	if (!value)
		return S_OK;
	if (room < size)
		return NS_E_SDK_BUFFERTOOSMALL;
	memcpy(value, &settings[index].value, size);
	return S_OK;
}

HRESULT film_set_setting(film *self, DWORD number, const WCHAR *name, WMT_ATTR_DATATYPE type, const BYTE *value, WORD length)
{
	if (!output_numbered(self, number) || !name || !value || !length)
		return E_INVALIDARG;
	return setting_index(name) == ARRAYSIZE(settings) ? NS_E_UNSUPPORTED_PROPERTY : S_OK;
}
