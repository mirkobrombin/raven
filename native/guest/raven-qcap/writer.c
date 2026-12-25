/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven qcap component: the filter that writes a stream to a file. The times of a sample are the positions of its bytes, and a filter
 * that has to go back to what it wrote asks the pin for the file as an IStream. */
#include "qcap.h"

typedef struct {
	filter filter;
	IFileSinkFilter2 sink;
	IAMFilterMiscFlags flags;
	IUnknown *seeking;
	WCHAR *path;
	AM_MEDIA_TYPE type;
	DWORD mode;
	HANDLE file;
	CRITICAL_SECTION lock;
	/* All was written, and the graph has not been told of it. */
	BOOL ended, running;
} writer;

static ULONG reference_writer(writer *self) { return reference_filter(&self->filter); }
static ULONG release_writer(writer *self) { return release_filter(&self->filter); }
static HRESULT query_writer(writer *self, REFIID iid, void **out) { return query_filter(&self->filter, iid, out); }

FACE_OF(writer, IFileSinkFilter2, sink, query_writer, reference_writer, release_writer)
FACE_OF(writer, IAMFilterMiscFlags, flags, query_writer, reference_writer, release_writer)

static ULONG WINAPI flags_get(IAMFilterMiscFlags *self) { return (void)self, AM_FILTER_MISC_FLAGS_IS_RENDERER; }
static IAMFilterMiscFlagsVtbl flags_table = {flags_query, flags_reference, flags_release, flags_get};

/* ---- the name of the file ---- */

static WCHAR *copy_text(const WCHAR *text)
{
	const SIZE_T size = (lstrlenW(text) + 1) * sizeof *text;
	WCHAR *const made = CoTaskMemAlloc(size);
	if (made)
		memcpy(made, text, size);
	return made;
}

static HRESULT WINAPI sink_set_name(IFileSinkFilter2 *self, LPCOLESTR path, const AM_MEDIA_TYPE *type)
{
	writer *const mine = of_sink(self);
	/* A file without a type takes any stream of bytes. */
	AM_MEDIA_TYPE copy = {.majortype = MEDIATYPE_Stream};
	WCHAR *name;
	HRESULT status;
	if (!path)
		return E_POINTER;
	if (mine->filter.state != State_Stopped)
		return VFW_E_NOT_STOPPED;
	if (type && FAILED(status = copy_type(&copy, type)))
		return status;
	if (!(name = copy_text(path))) {
		clear_type(&copy);
		return E_OUTOFMEMORY;
	}
	CoTaskMemFree(mine->path);
	clear_type(&mine->type);
	mine->path = name;
	mine->type = copy;
	return S_OK;
}

static HRESULT WINAPI sink_name(IFileSinkFilter2 *self, LPOLESTR *path, AM_MEDIA_TYPE *type)
{
	writer *const mine = of_sink(self);
	if (!path)
		return E_POINTER;
	*path = NULL;
	if (mine->path && !(*path = copy_text(mine->path)))
		return E_OUTOFMEMORY;
	return type ? copy_type(type, &mine->type) : S_OK;
}

static HRESULT WINAPI sink_set_mode(IFileSinkFilter2 *self, DWORD mode)
{
	if (mode & ~(DWORD)AM_FILE_OVERWRITE)
		return E_INVALIDARG;
	of_sink(self)->mode = mode;
	return S_OK;
}
static HRESULT WINAPI sink_mode(IFileSinkFilter2 *self, DWORD *out) { return out ? (*out = of_sink(self)->mode, S_OK) : E_POINTER; }

static IFileSinkFilter2Vtbl sink_table = {sink_query, sink_reference, sink_release, sink_set_name, sink_name, sink_set_mode, sink_mode};

static HRESULT open_file(const writer *self, DWORD how, HANDLE *out)
{
	if (!self->path)
		return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
	*out = CreateFileW(self->path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, how, FILE_ATTRIBUTE_NORMAL, NULL);
	if (*out != INVALID_HANDLE_VALUE)
		return S_OK;
	*out = NULL;
	return HRESULT_FROM_WIN32(GetLastError());
}

/* ---- the file as a stream ---- */

typedef struct {
	IStream face;
	LONG references;
	HANDLE file;
} stream;

static ULONG reference_stream(stream *self) { return InterlockedIncrement(&self->references); }
static ULONG release_stream(stream *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		CloseHandle(self->file);
		LocalFree(self);
	}
	return left;
}
static HRESULT query_stream(stream *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IStream) || same(iid, &IID_ISequentialStream) ? self : NULL;
	return *out ? reference_stream(self), S_OK : E_NOINTERFACE;
}
FACE_OF(stream, IStream, face, query_stream, reference_stream, release_stream)

static HRESULT outcome(BOOL good) { return good ? S_OK : HRESULT_FROM_WIN32(GetLastError()); }
static HRESULT WINAPI stream_read(IStream *self, void *bytes, ULONG size, ULONG *out)
{
	DWORD done = 0;
	const HRESULT status = outcome(ReadFile(of_face(self)->file, bytes, size, &done, NULL));
	if (out)
		*out = done;
	return SUCCEEDED(status) && done < size ? S_FALSE : status;
}
static HRESULT WINAPI stream_write(IStream *self, const void *bytes, ULONG size, ULONG *out)
{
	DWORD done = 0;
	const HRESULT status = outcome(WriteFile(of_face(self)->file, bytes, size, &done, NULL));
	if (out)
		*out = done;
	return status;
}
static HRESULT WINAPI stream_seek(IStream *self, LARGE_INTEGER by, DWORD from, ULARGE_INTEGER *out)
{
	return from > STREAM_SEEK_END ? STG_E_INVALIDFUNCTION : outcome(SetFilePointerEx(of_face(self)->file, by, (LARGE_INTEGER *)out, from));
}
static HRESULT WINAPI stream_size(IStream *self, ULARGE_INTEGER size)
{
	const HANDLE file = of_face(self)->file;
	LARGE_INTEGER end = {.QuadPart = (LONGLONG)size.QuadPart}, now;
	if (!SetFilePointerEx(file, (LARGE_INTEGER){0}, &now, FILE_CURRENT) || !SetFilePointerEx(file, end, NULL, FILE_BEGIN))
		return outcome(FALSE);
	const HRESULT status = outcome(SetEndOfFile(file));
	SetFilePointerEx(file, now, NULL, FILE_BEGIN);
	return status;
}
static HRESULT WINAPI stream_copy(IStream *self, IStream *to, ULARGE_INTEGER size, ULARGE_INTEGER *read, ULARGE_INTEGER *written)
{
	BYTE part[4096];
	ULONGLONG left = size.QuadPart, taken = 0, given = 0;
	HRESULT status = S_OK;
	if (!to)
		return STG_E_INVALIDPOINTER;
	while (left && SUCCEEDED(status)) {
		ULONG got = 0, put = 0;
		status = stream_read(self, part, (ULONG)min(left, sizeof part), &got);
		if (FAILED(status) || !got)
			break;
		status = IStream_Write(to, part, got, &put);
		left -= got, taken += got, given += put;
	}
	if (read)
		read->QuadPart = taken;
	if (written)
		written->QuadPart = given;
	return FAILED(status) ? status : S_OK;
}
static HRESULT WINAPI stream_commit(IStream *self, DWORD flags) { return (void)flags, outcome(FlushFileBuffers(of_face(self)->file)); }
static HRESULT WINAPI stream_revert(IStream *self) { return (void)self, S_OK; }
static HRESULT WINAPI stream_lock(IStream *self, ULARGE_INTEGER at, ULARGE_INTEGER size, DWORD kind) { return (void)self, (void)at, (void)size, (void)kind, STG_E_INVALIDFUNCTION; }
static HRESULT WINAPI stream_about(IStream *self, STATSTG *out, DWORD flags)
{
	(void)flags;
	if (!out)
