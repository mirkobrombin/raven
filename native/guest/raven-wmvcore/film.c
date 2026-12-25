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
