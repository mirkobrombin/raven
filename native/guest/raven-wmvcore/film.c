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
