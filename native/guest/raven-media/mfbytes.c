/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven Media Foundation component: byte streams over files and over the streams of COM. */
#include "mfplat.h"
#include <shlwapi.h>

typedef struct {
	IMFByteStream face;
	IMFAttributes attributes_face;
	IMFAttributes *attributes;
	LONG references;
	/* The position belongs to the stream below, so each access to it is one step under the lock. */
	CRITICAL_SECTION lock;
	IStream *stream;
	DWORD capabilities;
	/* A temporary file goes with the stream. */
	WCHAR *temporary;
} byte_stream;

/* A read or a write another thread does. It is the object of the result the program gets. */
typedef struct {
	IUnknown face;
	IMFAsyncCallback callback;
	LONG references;
	byte_stream *stream;
	IMFAsyncResult *result;
	BYTE *bytes;
	ULONG size, done;
	BOOL write;
} transfer;

static byte_stream *stream_of_attributes(IMFAttributes *self) { return CONTAINING_RECORD(self, byte_stream, attributes_face); }

/* ---- transfers ---- */

static HRESULT WINAPI transfer_query(IUnknown *self, REFIID iid, void **out)
{
	*out = guid_equal(iid, &IID_IUnknown) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IUnknown_AddRef(self);
	return S_OK;
}

static ULONG WINAPI transfer_reference(IUnknown *self) { return (ULONG)InterlockedIncrement(&((transfer *)self)->references); }

static ULONG WINAPI transfer_release(IUnknown *self)
{
	transfer *item = (transfer *)self;
	const LONG left = InterlockedDecrement(&item->references);
	if (!left) {
		IMFByteStream_Release(&item->stream->face);
		LocalFree(item);
	}
	return (ULONG)left;
}

static IUnknownVtbl transfer_table = {transfer_query, transfer_reference, transfer_release};

static transfer *transfer_of(IMFAsyncCallback *self) { return CONTAINING_RECORD(self, transfer, callback); }

static HRESULT WINAPI work_query(IMFAsyncCallback *self, REFIID iid, void **out)
{
	*out = guid_equal(iid, &IID_IUnknown) || guid_equal(iid, &IID_IMFAsyncCallback) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMFAsyncCallback_AddRef(self);
	return S_OK;
}

static ULONG WINAPI work_reference(IMFAsyncCallback *self) { return transfer_reference(&transfer_of(self)->face); }
static ULONG WINAPI work_release(IMFAsyncCallback *self) { return transfer_release(&transfer_of(self)->face); }
static HRESULT WINAPI work_parameters(IMFAsyncCallback *self, DWORD *flags, DWORD *queue) { return E_NOTIMPL; }

static HRESULT WINAPI work_invoke(IMFAsyncCallback *self, IMFAsyncResult *unused)
{
	transfer *item = transfer_of(self);
	IMFAsyncResult *result = item->result;
	IMFByteStream *stream = &item->stream->face;
	item->result = NULL;
	IMFAsyncResult_SetStatus(result, item->write ? IMFByteStream_Write(stream, item->bytes, item->size, &item->done) :
		IMFByteStream_Read(stream, item->bytes, item->size, &item->done));
	MFInvokeCallback(result);
	IMFAsyncResult_Release(result);
	return S_OK;
}

static IMFAsyncCallbackVtbl work_table = {work_query, work_reference, work_release, work_parameters, work_invoke};

static HRESULT begin_transfer(byte_stream *stream, BYTE *bytes, ULONG size, BOOL write, IMFAsyncCallback *callback, IUnknown *state)
{
	transfer *item;
	HRESULT status;
	if (!callback || (!bytes && size))
		return E_INVALIDARG;
	if (!(item = LocalAlloc(LPTR, sizeof *item)))
		return E_OUTOFMEMORY;
	item->face.lpVtbl = &transfer_table;
	item->callback.lpVtbl = &work_table;
	item->references = 1;
	item->stream = stream;
	item->bytes = bytes;
	item->size = size;
	item->write = write;
	IMFByteStream_AddRef(&stream->face);
	status = MFCreateAsyncResult(&item->face, callback, state, &item->result);
	if (SUCCEEDED(status) && FAILED(status = MFPutWorkItem(MFASYNC_CALLBACK_QUEUE_STANDARD, &item->callback, NULL)))
		IMFAsyncResult_Release(item->result);
	IUnknown_Release(&item->face);
	return status;
}

static HRESULT end_transfer(IMFAsyncResult *result, BOOL write, ULONG *done)
{
	IUnknown *object;
	HRESULT status;
	if (!result || !done)
		return E_INVALIDARG;
	*done = 0;
	if (FAILED(status = IMFAsyncResult_GetObject(result, &object)))
		return status;
	if (object->lpVtbl != &transfer_table || ((transfer *)object)->write != write) {
		status = E_INVALIDARG;
	} else {
		*done = ((transfer *)object)->done;
		status = IMFAsyncResult_GetStatus(result);
	}
	IUnknown_Release(object);
	return status;
}

/* ---- the stream ---- */

static HRESULT WINAPI bytes_query(IMFByteStream *self, REFIID iid, void **out)
{
	byte_stream *stream = (byte_stream *)self;
	if (!out)
		return E_POINTER;
	*out = guid_equal(iid, &IID_IUnknown) || guid_equal(iid, &IID_IMFByteStream) ? (void *)self :
		guid_equal(iid, &IID_IMFAttributes) ? (void *)&stream->attributes_face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMFByteStream_AddRef(self);
	return S_OK;
}

static ULONG WINAPI bytes_reference(IMFByteStream *self) { return (ULONG)InterlockedIncrement(&((byte_stream *)self)->references); }

static HRESULT WINAPI bytes_close(IMFByteStream *self)
{
	byte_stream *stream = (byte_stream *)self;
	EnterCriticalSection(&stream->lock);
	if (stream->stream)
		IStream_Release(stream->stream);
	stream->stream = NULL;
	if (stream->temporary) {
		DeleteFileW(stream->temporary);
		LocalFree(stream->temporary);
		stream->temporary = NULL;
	}
	LeaveCriticalSection(&stream->lock);
	return S_OK;
}

static ULONG WINAPI bytes_release(IMFByteStream *self)
{
	byte_stream *stream = (byte_stream *)self;
	const LONG left = InterlockedDecrement(&stream->references);
	if (left)
		return (ULONG)left;
	bytes_close(self);
	DeleteCriticalSection(&stream->lock);
	IMFAttributes_Release(stream->attributes);
	LocalFree(stream);
	return 0;
}

static HRESULT WINAPI bytes_capabilities(IMFByteStream *self, DWORD *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = ((byte_stream *)self)->capabilities;
	return S_OK;
}

/* Runs `step` on the stream below, unless it was closed. */
#define WITH_STREAM(self, step) \
	byte_stream *stream = (byte_stream *)self; \
	HRESULT status = MF_E_INVALIDREQUEST; \
	EnterCriticalSection(&stream->lock); \
	if (stream->stream) \
		status = step; \
	LeaveCriticalSection(&stream->lock); \
	return status

static HRESULT read_length(IStream *stream, QWORD *out)
{
	STATSTG about;
	const HRESULT status = IStream_Stat(stream, &about, STATFLAG_NONAME);
	*out = SUCCEEDED(status) ? about.cbSize.QuadPart : 0;
	return status;
}

static HRESULT move(IStream *stream, LONGLONG offset, DWORD origin, QWORD *out)
{
	LARGE_INTEGER by;
	ULARGE_INTEGER now;
	HRESULT status;
	by.QuadPart = offset;
	status = IStream_Seek(stream, by, origin, &now);
	if (out)
		*out = SUCCEEDED(status) ? now.QuadPart : 0;
	return status;
}

static HRESULT at_end(IStream *stream, WINBOOL *out)
{
	QWORD length, position;
	HRESULT status = read_length(stream, &length);
	if (SUCCEEDED(status))
		status = move(stream, 0, STREAM_SEEK_CUR, &position);
	*out = SUCCEEDED(status) && position >= length;
	return status;
}

static HRESULT resize(IStream *stream, QWORD length)
{
	ULARGE_INTEGER size;
	size.QuadPart = length;
	return IStream_SetSize(stream, size);
}

static HRESULT read_bytes(IStream *stream, BYTE *bytes, ULONG size, ULONG *done)
{
	const HRESULT status = IStream_Read(stream, bytes, size, done);
	return FAILED(status) ? status : S_OK;
}

static HRESULT WINAPI bytes_length(IMFByteStream *self, QWORD *out)
{
	if (!out)
		return E_INVALIDARG;
	WITH_STREAM(self, read_length(stream->stream, out));
}

static HRESULT WINAPI bytes_set_length(IMFByteStream *self, QWORD length) { WITH_STREAM(self, resize(stream->stream, length)); }

static HRESULT WINAPI bytes_position(IMFByteStream *self, QWORD *out)
{
	if (!out)
		return E_INVALIDARG;
	WITH_STREAM(self, move(stream->stream, 0, STREAM_SEEK_CUR, out));
}

static HRESULT WINAPI bytes_set_position(IMFByteStream *self, QWORD position) { WITH_STREAM(self, move(stream->stream, (LONGLONG)position, STREAM_SEEK_SET, NULL)); }

static HRESULT WINAPI bytes_ended(IMFByteStream *self, WINBOOL *out)
{
	if (!out)
		return E_INVALIDARG;
	WITH_STREAM(self, at_end(stream->stream, out));
}

static HRESULT WINAPI bytes_read(IMFByteStream *self, BYTE *bytes, ULONG size, ULONG *done)
{
	if (!done || (!bytes && size))
		return E_INVALIDARG;
	*done = 0;
	WITH_STREAM(self, read_bytes(stream->stream, bytes, size, done));
}

static HRESULT WINAPI bytes_begin_read(IMFByteStream *self, BYTE *bytes, ULONG size, IMFAsyncCallback *callback, IUnknown *state)
{
	return begin_transfer((byte_stream *)self, bytes, size, FALSE, callback, state);
}

static HRESULT WINAPI bytes_end_read(IMFByteStream *self, IMFAsyncResult *result, ULONG *done) { return end_transfer(result, FALSE, done); }

static HRESULT WINAPI bytes_write(IMFByteStream *self, const BYTE *bytes, ULONG size, ULONG *done)
{
	if (!done || (!bytes && size))
		return E_INVALIDARG;
	*done = 0;
	WITH_STREAM(self, stream->capabilities & MFBYTESTREAM_IS_WRITABLE ? IStream_Write(stream->stream, bytes, size, done) : E_ACCESSDENIED);
}

static HRESULT WINAPI bytes_begin_write(IMFByteStream *self, const BYTE *bytes, ULONG size, IMFAsyncCallback *callback, IUnknown *state)
{
	return begin_transfer((byte_stream *)self, (BYTE *)bytes, size, TRUE, callback, state);
}

static HRESULT WINAPI bytes_end_write(IMFByteStream *self, IMFAsyncResult *result, ULONG *done) { return end_transfer(result, TRUE, done); }

static HRESULT WINAPI bytes_seek(IMFByteStream *self, MFBYTESTREAM_SEEK_ORIGIN origin, LONGLONG offset, DWORD flags, QWORD *out)
{
	if (origin != msoBegin && origin != msoCurrent)
		return E_INVALIDARG;
	WITH_STREAM(self, move(stream->stream, offset, origin == msoBegin ? STREAM_SEEK_SET : STREAM_SEEK_CUR, out));
}

static HRESULT WINAPI bytes_flush(IMFByteStream *self) { WITH_STREAM(self, IStream_Commit(stream->stream, STGC_DEFAULT)); }

static IMFByteStreamVtbl bytes_table = {
	bytes_query, bytes_reference, bytes_release, bytes_capabilities, bytes_length, bytes_set_length, bytes_position, bytes_set_position, bytes_ended,
	bytes_read, bytes_begin_read, bytes_end_read, bytes_write, bytes_begin_write, bytes_end_write, bytes_seek, bytes_flush, bytes_close
};

/* ---- its attributes ---- */

static HRESULT WINAPI about_query(IMFAttributes *self, REFIID iid, void **out) { return bytes_query(&stream_of_attributes(self)->face, iid, out); }
static ULONG WINAPI about_reference(IMFAttributes *self) { return bytes_reference(&stream_of_attributes(self)->face); }
static ULONG WINAPI about_release(IMFAttributes *self) { return bytes_release(&stream_of_attributes(self)->face); }

/* These methods are called on the second face of the object. */
#undef FORWARD
#define FORWARD(prefix, iface, type, name, parameters, arguments) \
static HRESULT WINAPI prefix##_##name parameters { IMFAttributes *store = stream_of_attributes(self)->attributes; return store->lpVtbl->name arguments; }
FORWARD_ATTRIBUTES(about, IMFAttributes, byte_stream)

static IMFAttributesVtbl about_table = {about_query, about_reference, about_release, ATTRIBUTE_METHODS(about)};

/* ---- making them ---- */

static HRESULT make_stream(IStream *over, DWORD capabilities, IMFByteStream **out)
{
	byte_stream *stream = LocalAlloc(LPTR, sizeof *stream);
	HRESULT status = stream ? MFCreateAttributes(&stream->attributes, 4) : E_OUTOFMEMORY;
	if (FAILED(status)) {
		LocalFree(stream);
		return status;
	}
	stream->face.lpVtbl = &bytes_table;
	stream->attributes_face.lpVtbl = &about_table;
	stream->references = 1;
	stream->capabilities = capabilities;
	stream->stream = over;
	IStream_AddRef(over);
	InitializeCriticalSection(&stream->lock);
	*out = &stream->face;
	return S_OK;
}

__declspec(dllexport) HRESULT WINAPI MFCreateMFByteStreamOnStream(IStream *over, IMFByteStream **out)
{
	STATSTG about;
	DWORD capabilities = MFBYTESTREAM_IS_READABLE | MFBYTESTREAM_IS_SEEKABLE;
	if (!over || !out)
		return E_INVALIDARG;
	*out = NULL;
	if (FAILED(IStream_Stat(over, &about, STATFLAG_NONAME)) || about.grfMode & (STGM_WRITE | STGM_READWRITE))
		capabilities |= MFBYTESTREAM_IS_WRITABLE;
	return make_stream(over, capabilities, out);
}

/* What a program names a file by is its path or its file: address. */
static HRESULT path_of(LPCWSTR name, WCHAR *path, DWORD room)
{
	if (PathIsURLW(name))
		return PathCreateFromUrlW(name, path, &room, 0);
	return lstrlenW(name) < (int)room ? (lstrcpyW(path, name), S_OK) : HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
}

static HRESULT open_file(MF_FILE_ACCESSMODE access, MF_FILE_OPENMODE mode, LPCWSTR path, IMFByteStream **out)
{
	static const DWORD accesses[] = {STGM_READ, STGM_WRITE, STGM_READWRITE};
	const BOOL writes = access != MF_ACCESSMODE_READ, exists = GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
	const BOOL anew = mode == MF_OPENMODE_RESET_IF_EXIST || mode == MF_OPENMODE_DELETE_IF_EXIST;
	DWORD how, capabilities = MFBYTESTREAM_IS_SEEKABLE;
	QWORD length;
	IStream *stream;
	HRESULT status;
	if (access < MF_ACCESSMODE_READ || access > MF_ACCESSMODE_READWRITE || (int)mode < 0 || mode > MF_OPENMODE_DELETE_IF_EXIST)
		return E_INVALIDARG;
	if (exists && mode == MF_OPENMODE_FAIL_IF_EXIST)
		return HRESULT_FROM_WIN32(ERROR_FILE_EXISTS);
	how = accesses[access - 1] | (writes ? STGM_SHARE_EXCLUSIVE : STGM_SHARE_DENY_WRITE) | (anew && writes ? STGM_CREATE : 0);
	status = SHCreateStreamOnFileEx(path, how, FILE_ATTRIBUTE_NORMAL, writes && mode != MF_OPENMODE_FAIL_IF_NOT_EXIST && (anew || !exists), NULL, &stream);
	if (FAILED(status))
		return status;
	if (access & MF_ACCESSMODE_READ)
		capabilities |= MFBYTESTREAM_IS_READABLE;
	if (writes)
		capabilities |= MFBYTESTREAM_IS_WRITABLE;
	if (mode == MF_OPENMODE_APPEND_IF_EXIST)
		status = move(stream, 0, STREAM_SEEK_END, &length);
	if (SUCCEEDED(status))
		status = make_stream(stream, capabilities, out);
	IStream_Release(stream);
	return status;
}

__declspec(dllexport) HRESULT WINAPI MFCreateFile(MF_FILE_ACCESSMODE access, MF_FILE_OPENMODE mode, MF_FILE_FLAGS flags, LPCWSTR name, IMFByteStream **out)
{
	WIN32_FILE_ATTRIBUTE_DATA about;
	WCHAR path[2048];
	HRESULT status;
	if (!name || !out)
		return E_INVALIDARG;
	*out = NULL;
	if (FAILED(status = path_of(name, path, ARRAYSIZE(path))) || FAILED(status = open_file(access, mode, path, out)))
		return status;
	IMFAttributes_SetString(((byte_stream *)*out)->attributes, &MF_BYTESTREAM_ORIGIN_NAME, name);
	if (GetFileAttributesExW(path, GetFileExInfoStandard, &about))
		IMFAttributes_SetBlob(((byte_stream *)*out)->attributes, &MF_BYTESTREAM_LAST_MODIFIED_TIME, (UINT8 *)&about.ftLastWriteTime, sizeof about.ftLastWriteTime);
	return S_OK;
}

__declspec(dllexport) HRESULT WINAPI MFCreateTempFile(MF_FILE_ACCESSMODE access, MF_FILE_OPENMODE mode, MF_FILE_FLAGS flags, IMFByteStream **out)
{
	WCHAR folder[MAX_PATH], path[MAX_PATH];
	WCHAR *kept;
	HRESULT status;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!GetTempPathW(ARRAYSIZE(folder), folder) || !GetTempFileNameW(folder, L"mf", 0, path))
		return HRESULT_FROM_WIN32(GetLastError());
	/* The name was taken by making the file, so whether it exists says nothing here. */
	status = open_file(access, MF_OPENMODE_RESET_IF_EXIST, path, out);
	if (SUCCEEDED(status) && (kept = LocalAlloc(LPTR, (lstrlenW(path) + 1) * sizeof *kept))) {
		lstrcpyW(kept, path);
		((byte_stream *)*out)->temporary = kept;
		return S_OK;
	}
	if (*out)
		IMFByteStream_Release(*out);
	*out = NULL;
	DeleteFileW(path);
	return FAILED(status) ? status : E_OUTOFMEMORY;
}
