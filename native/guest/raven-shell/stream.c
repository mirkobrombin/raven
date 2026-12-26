/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: streams over files (SHCreateStreamOnFile, SHCreateStreamOnFileEx) and registry values (SHOpenRegStream).
 *
 * The stream holds the file handle it opened and reads, writes and seeks through it; its storage modes choose the access, the sharing
 * and whether the file is created, as the shell's file streams do. */
#define CINTERFACE
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objidl.h>

typedef struct {
	const IStreamVtbl *vtbl;
	LONG refs;
	HANDLE file;
	DWORD mode;
	WCHAR name[MAX_PATH];
} FileStream;

static HRESULT last_error(void)
{
	return HRESULT_FROM_WIN32(GetLastError());
}

static HRESULT WINAPI stream_query(IStream *iface, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (InlineIsEqualGUID(iid, &IID_IUnknown) || InlineIsEqualGUID(iid, &IID_ISequentialStream) || InlineIsEqualGUID(iid, &IID_IStream)) {
		*out = iface;
		IStream_AddRef(iface);
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

static ULONG WINAPI stream_add(IStream *iface)
{
	return InterlockedIncrement(&((FileStream *)iface)->refs);
}

static ULONG WINAPI stream_release(IStream *iface)
{
	FileStream *stream = (FileStream *)iface;
	const ULONG refs = InterlockedDecrement(&stream->refs);
	if (!refs) {
		CloseHandle(stream->file);
		HeapFree(GetProcessHeap(), 0, stream);
	}
	return refs;
}

static HRESULT WINAPI stream_read(IStream *iface, void *buffer, ULONG size, ULONG *done)
{
	DWORD read = 0;
	/* What cannot be read, as from a stream opened for writing alone, ends the stream. */
	ReadFile(((FileStream *)iface)->file, buffer, size, &read, NULL);
	if (done)
		*done = read;
	return read == size ? S_OK : S_FALSE;
}

static HRESULT WINAPI stream_write(IStream *iface, const void *buffer, ULONG size, ULONG *done)
{
	DWORD written = 0;
	if ((((FileStream *)iface)->mode & 3) == STGM_READ)
		return STG_E_ACCESSDENIED;
	if (!WriteFile(((FileStream *)iface)->file, buffer, size, &written, NULL))
		return last_error();
	if (done)
		*done = written;
	return S_OK;
}

static HRESULT WINAPI stream_seek(IStream *iface, LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER *position)
{
	LARGE_INTEGER moved;
	if (origin > STREAM_SEEK_END)
		return E_INVALIDARG;
	if (!SetFilePointerEx(((FileStream *)iface)->file, move, &moved, origin))
		return last_error();
	if (position)
		position->QuadPart = moved.QuadPart;
	return S_OK;
}

static HRESULT WINAPI stream_size(IStream *iface, ULARGE_INTEGER size)
{
	FileStream *stream = (FileStream *)iface;
	LARGE_INTEGER zero = {0}, here, end;
	/* A stream for reading alone keeps its size and does not tell. */
	if ((stream->mode & 3) == STGM_READ)
		return S_OK;
	if (!SetFilePointerEx(stream->file, zero, &here, FILE_CURRENT))
		return last_error();
	end.QuadPart = (LONGLONG)size.QuadPart;
	if (!SetFilePointerEx(stream->file, end, NULL, FILE_BEGIN) || !SetEndOfFile(stream->file)) {
		const HRESULT result = last_error();
		SetFilePointerEx(stream->file, here, NULL, FILE_BEGIN);
		return result;
	}
	SetFilePointerEx(stream->file, here, NULL, FILE_BEGIN);
	return S_OK;
}

static HRESULT WINAPI stream_copy(IStream *iface, IStream *target, ULARGE_INTEGER size, ULARGE_INTEGER *read_total, ULARGE_INTEGER *written_total)
{
	BYTE buffer[4096];
	ULONGLONG read_sum = 0, written_sum = 0;
	HRESULT result = S_OK;
	if (!target && size.QuadPart)
		return STG_E_INVALIDPOINTER;
	while (read_sum < size.QuadPart) {
		const ULONG want = size.QuadPart - read_sum < sizeof buffer ? (ULONG)(size.QuadPart - read_sum) : sizeof buffer;
		ULONG read = 0, written = 0;
		result = stream_read(iface, buffer, want, &read);
		if (FAILED(result) || !read)
			break;
		read_sum += read;
		result = IStream_Write(target, buffer, read, &written);
		written_sum += written;
		if (FAILED(result) || written != read)
			break;
	}
	if (read_total)
		read_total->QuadPart = read_sum;
	if (written_total)
		written_total->QuadPart = written_sum;
	return FAILED(result) ? result : S_OK;
}

static HRESULT WINAPI stream_commit(IStream *iface, DWORD flags)
{
	return S_OK;
}

static HRESULT WINAPI stream_revert(IStream *iface)
{
	return E_NOTIMPL;
}

/* Regions are locked by nobody here, as in Windows. */
static HRESULT WINAPI stream_lock(IStream *iface, ULARGE_INTEGER offset, ULARGE_INTEGER size, DWORD type)
{
	return S_OK;
}

static HRESULT WINAPI stream_stat(IStream *iface, STATSTG *stat, DWORD flags)
{
	FileStream *stream = (FileStream *)iface;
	BY_HANDLE_FILE_INFORMATION information;
	if (!stat)
		return STG_E_INVALIDPOINTER;
	if (!GetFileInformationByHandle(stream->file, &information))
		return last_error();
	ZeroMemory(stat, sizeof *stat);
	if (!(flags & STATFLAG_NONAME)) {
		const int bytes = (lstrlenW(stream->name) + 1) * sizeof(WCHAR);
		if (!(stat->pwcsName = CoTaskMemAlloc(bytes)))
			return E_OUTOFMEMORY;
		CopyMemory(stat->pwcsName, stream->name, bytes);
	}
	stat->type = STGTY_STREAM;
	stat->cbSize.u.LowPart = information.nFileSizeLow;
	stat->cbSize.u.HighPart = information.nFileSizeHigh;
	stat->mtime = information.ftLastWriteTime;
	stat->ctime = information.ftCreationTime;
	stat->atime = information.ftLastAccessTime;
	stat->grfMode = stream->mode;
	return S_OK;
}

static HRESULT WINAPI stream_clone(IStream *iface, IStream **clone)
{
	if (clone)
		*clone = NULL;
	return E_NOTIMPL;
}

static const IStreamVtbl stream_vtbl = {stream_query, stream_add, stream_release, stream_read, stream_write, stream_seek, stream_size, stream_copy,
	stream_commit, stream_revert, stream_lock, stream_lock, stream_stat, stream_clone};

static HRESULT open_stream(LPCWSTR path, DWORD mode, DWORD share, DWORD disposition, DWORD attributes, IStream **out)
{
	const DWORD wanted = mode & 3, access = wanted == STGM_READ ? GENERIC_READ : wanted == STGM_WRITE ? GENERIC_WRITE : GENERIC_READ | GENERIC_WRITE;
	*out = NULL;
	HANDLE file = CreateFileW(path, access, share, NULL, disposition, attributes ? attributes : FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return last_error();
	FileStream *stream = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *stream);
	if (!stream) {
		CloseHandle(file);
		return E_OUTOFMEMORY;
	}
	stream->vtbl = &stream_vtbl;
	stream->refs = 1;
	stream->file = file;
	stream->mode = mode;
	/* The stream is named by the file alone, without its folder. */
	const WCHAR *name = path;
	for (const WCHAR *at = path; *at; ++at)
		if (*at == L'\\' || *at == L'/' || *at == L':')
			name = at + 1;
	lstrcpynW(stream->name, name, MAX_PATH);
	*out = (IStream *)stream;
	return S_OK;
}

/* What others may do with the file meanwhile; anything that is no sharing mode lets them do all. */
static DWORD sharing(DWORD mode)
{
	switch (mode & 0x70) {
	case STGM_SHARE_EXCLUSIVE:
		return 0;
	case STGM_SHARE_DENY_WRITE:
		return FILE_SHARE_READ;
	case STGM_SHARE_DENY_READ:
		return FILE_SHARE_WRITE;
	}
	return FILE_SHARE_READ | FILE_SHARE_WRITE;
}

HRESULT WINAPI SHCreateStreamOnFileEx(LPCWSTR path, DWORD mode, DWORD attributes, BOOL create, IStream *pattern, IStream **out)
{
	if (!path || !out)
		return E_INVALIDARG;
	*out = NULL;
	if ((mode & 3) == 3 || ((mode & 3) == STGM_READ && mode & STGM_TRANSACTED))
		return E_INVALIDARG;
	/* STGM_CREATE replaces the file; otherwise an existing file is opened, or a new one made when the caller asks for it. */
	return open_stream(path, mode, sharing(mode), mode & STGM_CREATE ? CREATE_ALWAYS : create ? CREATE_NEW : OPEN_EXISTING, attributes, out);
}

/* The older function knows fewer modes, shares a file it makes with everybody, and finds no path where a folder or nothing is named. */
HRESULT WINAPI SHCreateStreamOnFileW(LPCWSTR path, DWORD mode, IStream **out)
{
	if (!path || !out)
		return E_INVALIDARG;
	*out = NULL;
	if (mode & ~(DWORD)(3 | 0x70 | STGM_CREATE))
		return E_INVALIDARG;
	const DWORD attributes = *path ? GetFileAttributesW(path) : FILE_ATTRIBUTE_DIRECTORY;
	if (attributes != INVALID_FILE_ATTRIBUTES && attributes & FILE_ATTRIBUTE_DIRECTORY)
		return HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
	return open_stream(path, mode, mode & STGM_CREATE ? FILE_SHARE_READ | FILE_SHARE_WRITE : sharing(mode), mode & STGM_CREATE ? CREATE_ALWAYS : OPEN_EXISTING, 0, out);
}

HRESULT WINAPI SHCreateStreamOnFileA(LPCSTR path, DWORD mode, IStream **out)
{
	WCHAR wide[MAX_PATH];
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!path || !MultiByteToWideChar(CP_ACP, 0, path, -1, wide, MAX_PATH))
		return HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
	return SHCreateStreamOnFileW(wide, mode, out);
}

/* Streams over a registry value (SHOpenRegStream2, SHOpenRegStream, OpenRegStream): the value's bytes are read into memory when the
 * stream opens, and a stream opened for writing stores what it then holds back into the value, as binary data, when it is released. */
typedef struct {
	const IStreamVtbl *vtbl;
	LONG refs;
	BYTE *data;
	DWORD size, capacity, position;
	HKEY key;
	WCHAR value[256];
	BOOL writable, changed;
} RegistryStream;

static ULONG WINAPI registry_release(IStream *iface)
{
	RegistryStream *stream = (RegistryStream *)iface;
	const ULONG refs = InterlockedDecrement(&stream->refs);
	if (!refs) {
		if (stream->key) {
			if (stream->writable && stream->changed)
				RegSetValueExW(stream->key, stream->value[0] ? stream->value : NULL, 0, REG_BINARY, stream->data, stream->size);
			RegCloseKey(stream->key);
		}
		HeapFree(GetProcessHeap(), 0, stream->data);
		HeapFree(GetProcessHeap(), 0, stream);
	}
	return refs;
}

static ULONG WINAPI registry_add(IStream *iface)
{
	return InterlockedIncrement(&((RegistryStream *)iface)->refs);
}

static HRESULT WINAPI registry_read(IStream *iface, void *buffer, ULONG size, ULONG *done)
{
	RegistryStream *stream = (RegistryStream *)iface;
	const DWORD left = stream->position < stream->size ? stream->size - stream->position : 0, count = size < left ? size : left;
	CopyMemory(buffer, stream->data + stream->position, count);
	stream->position += count;
	if (done)
		*done = count;
	return count == size ? S_OK : S_FALSE;
}

static BOOL registry_room(RegistryStream *stream, DWORD size)
{
	if (size <= stream->capacity)
		return TRUE;
	DWORD capacity = stream->capacity ? stream->capacity : 256;
	while (capacity < size)
		capacity *= 2;
	BYTE *grown = stream->data ? HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, stream->data, capacity) :
		HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, capacity);
	if (!grown)
		return FALSE;
	stream->data = grown;
	stream->capacity = capacity;
	return TRUE;
}

static HRESULT WINAPI registry_write(IStream *iface, const void *buffer, ULONG size, ULONG *done)
{
	RegistryStream *stream = (RegistryStream *)iface;
	if (!stream->writable)
		return STG_E_ACCESSDENIED;
	if (!registry_room(stream, stream->position + size))
		return E_OUTOFMEMORY;
	CopyMemory(stream->data + stream->position, buffer, size);
	stream->position += size;
	if (stream->position > stream->size)
		stream->size = stream->position;
	stream->changed = TRUE;
	if (done)
		*done = size;
	return S_OK;
}

static HRESULT WINAPI registry_seek(IStream *iface, LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER *position)
{
	RegistryStream *stream = (RegistryStream *)iface;
	const LONGLONG base = origin == STREAM_SEEK_SET ? 0 : origin == STREAM_SEEK_CUR ? stream->position : origin == STREAM_SEEK_END ? stream->size : -1;
	if (base < 0)
		return STG_E_INVALIDFUNCTION;
	const LONGLONG target = base + move.QuadPart;
	if (target < 0 || target > 0x7fffffff)
		return STG_E_INVALIDFUNCTION;
	stream->position = (DWORD)target;
	if (position)
		position->QuadPart = stream->position;
	return S_OK;
}

static HRESULT WINAPI registry_size(IStream *iface, ULARGE_INTEGER size)
{
	RegistryStream *stream = (RegistryStream *)iface;
	if (!stream->writable)
		return STG_E_ACCESSDENIED;
	if (size.QuadPart > 0x7fffffff || !registry_room(stream, (DWORD)size.QuadPart))
		return E_OUTOFMEMORY;
	stream->size = (DWORD)size.QuadPart;
	stream->changed = TRUE;
	return S_OK;
}

static HRESULT WINAPI registry_copy(IStream *iface, IStream *target, ULARGE_INTEGER size, ULARGE_INTEGER *read_total, ULARGE_INTEGER *written_total)
{
	RegistryStream *stream = (RegistryStream *)iface;
	const DWORD left = stream->position < stream->size ? stream->size - stream->position : 0;
	const ULONG count = size.QuadPart < left ? (ULONG)size.QuadPart : left;
	ULONG written = 0;
	const HRESULT result = target ? IStream_Write(target, stream->data + stream->position, count, &written) : STG_E_INVALIDPOINTER;
	stream->position += count;
	if (read_total)
		read_total->QuadPart = count;
	if (written_total)
		written_total->QuadPart = written;
	return result;
}

static HRESULT WINAPI registry_stat(IStream *iface, STATSTG *stat, DWORD flags)
{
	if (!stat)
		return STG_E_INVALIDPOINTER;
	ZeroMemory(stat, sizeof *stat);
	stat->type = STGTY_STREAM;
	stat->cbSize.QuadPart = ((RegistryStream *)iface)->size;
	return S_OK;
}

static const IStreamVtbl registry_vtbl = {stream_query, registry_add, registry_release, registry_read, registry_write, registry_seek, registry_size,
	registry_copy, stream_commit, stream_revert, stream_lock, stream_lock, registry_stat, stream_clone};

/* The stream of a value; without the key, or with it unreadable, a stream that holds nothing when `fallback` asks for one, else NULL. */
static IStream *registry_stream(HKEY root, LPCWSTR subkey, LPCWSTR value, DWORD mode, BOOL fallback)
{
	RegistryStream *stream = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *stream);
	if (!stream)
		return NULL;
	stream->vtbl = &registry_vtbl;
	stream->refs = 1;
	stream->writable = (mode & 3) != STGM_READ;
	if (value)
		lstrcpynW(stream->value, value, 256);
	const LONG opened = stream->writable ? RegCreateKeyExW(root, subkey, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &stream->key, NULL) :
		RegOpenKeyExW(root, subkey, 0, KEY_READ, &stream->key);
	if (opened) {
		stream->key = NULL;
		if (!fallback) {
			HeapFree(GetProcessHeap(), 0, stream);
			return NULL;
		}
		stream->writable = FALSE;
		return (IStream *)stream;
	}
	DWORD size = 0;
	if (!RegQueryValueExW(stream->key, value, NULL, NULL, NULL, &size) && size && registry_room(stream, size) &&
		!RegQueryValueExW(stream->key, value, NULL, NULL, stream->data, &size))
		stream->size = size;
	return (IStream *)stream;
}

/* A stream over memory alone: the registry stream without its key, starting from a copy of the bytes given. */
IStream *WINAPI SHCreateMemStream(const BYTE *data, UINT size)
{
	RegistryStream *stream = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *stream);
	if (!stream)
		return NULL;
	stream->vtbl = &registry_vtbl;
	stream->refs = 1;
	stream->writable = TRUE;
	if (data && size) {
		if (!registry_room(stream, size)) {
			HeapFree(GetProcessHeap(), 0, stream);
			return NULL;
		}
		CopyMemory(stream->data, data, size);
		stream->size = size;
	}
	return (IStream *)stream;
}

static LPWSTR widened(LPCSTR text)
{
	if (!text)
		return NULL;
	const int length = MultiByteToWideChar(CP_ACP, 0, text, -1, NULL, 0);
	LPWSTR wide = HeapAlloc(GetProcessHeap(), 0, length * sizeof(WCHAR));
	if (wide)
		MultiByteToWideChar(CP_ACP, 0, text, -1, wide, length);
	return wide;
}

IStream *WINAPI SHOpenRegStream2W(HKEY root, LPCWSTR subkey, LPCWSTR value, DWORD mode)
{
	return registry_stream(root, subkey, value, mode, FALSE);
}

IStream *WINAPI SHOpenRegStream2A(HKEY root, LPCSTR subkey, LPCSTR value, DWORD mode)
{
	LPWSTR wide_key = widened(subkey), wide_value = widened(value);
	IStream *stream = registry_stream(root, wide_key, wide_value, mode, FALSE);
	HeapFree(GetProcessHeap(), 0, wide_key);
	HeapFree(GetProcessHeap(), 0, wide_value);
	return stream;
}

/* SHOpenRegStream never fails for a missing key: it gives an empty stream instead. */
IStream *WINAPI SHOpenRegStreamW(HKEY root, LPCWSTR subkey, LPCWSTR value, DWORD mode)
{
	return registry_stream(root, subkey, value, mode, TRUE);
}

IStream *WINAPI SHOpenRegStreamA(HKEY root, LPCSTR subkey, LPCSTR value, DWORD mode)
{
	LPWSTR wide_key = widened(subkey), wide_value = widened(value);
	IStream *stream = registry_stream(root, wide_key, wide_value, mode, TRUE);
	HeapFree(GetProcessHeap(), 0, wide_key);
	HeapFree(GetProcessHeap(), 0, wide_value);
	return stream;
}

/* The shell's own name for the same stream. */
IStream *WINAPI OpenRegStream(HKEY root, LPCWSTR subkey, LPCWSTR value, DWORD mode)
{
	return registry_stream(root, subkey, value, mode, TRUE);
}

/* ---- streams at once ---- */

/* The public header gives these functions the names of the interface's own macros, which this file uses. */
#undef IStream_Read
#undef IStream_Write
#define READ(stream, bytes, size, got) (stream)->lpVtbl->Read(stream, bytes, size, got)
#define WRITE(stream, bytes, size, put) (stream)->lpVtbl->Write(stream, bytes, size, put)

/* All of the bytes, or an error. */
HRESULT WINAPI IStream_Read(IStream *stream, void *bytes, ULONG size)
{
	ULONG got = 0;
	const HRESULT status = READ(stream, bytes, size, &got);
	return FAILED(status) ? status : got == size ? S_OK : E_FAIL;
}

HRESULT WINAPI IStream_Write(IStream *stream, const void *bytes, ULONG size)
{
	ULONG put = 0;
	const HRESULT status = WRITE(stream, bytes, size, &put);
	return FAILED(status) ? status : put == size ? S_OK : E_FAIL;
}

HRESULT WINAPI IStream_Reset(IStream *stream)
{
	static const LARGE_INTEGER start;
	return IStream_Seek(stream, start, STREAM_SEEK_SET, NULL);
}

HRESULT WINAPI IStream_Size(IStream *stream, ULARGE_INTEGER *size)
{
	STATSTG about = {0};
	const HRESULT status = IStream_Stat(stream, &about, STATFLAG_NONAME);
	if (SUCCEEDED(status))
		*size = about.cbSize;
	return status;
}

HRESULT WINAPI IStream_Copy(IStream *from, IStream *to, DWORD size)
{
	BYTE part[1024];
	HRESULT status = S_OK;
	while (SUCCEEDED(status) && size) {
		const DWORD now = size < sizeof part ? size : sizeof part;
		if (SUCCEEDED(status = IStream_Read(from, part, now)))
			status = IStream_Write(to, part, now);
		size -= now;
	}
	return status;
}

/* A string in a stream is its length in characters, in sixteen bits, and the characters. */
HRESULT WINAPI IStream_ReadStr(IStream *stream, PWSTR *out)
{
	WORD length;
	HRESULT status = IStream_Read(stream, &length, sizeof length);
	*out = NULL;
	if (FAILED(status))
		return status;
	if (!(*out = CoTaskMemAlloc((length + 1u) * sizeof **out)))
		return E_OUTOFMEMORY;
	if (FAILED(status = IStream_Read(stream, *out, length * sizeof **out))) {
		CoTaskMemFree(*out);
		*out = NULL;
		return status;
	}
	(*out)[length] = 0;
	return S_OK;
}

HRESULT WINAPI IStream_WriteStr(IStream *stream, PCWSTR text)
{
	const int length = lstrlenW(text);
	const WORD stored = (WORD)length;
	const HRESULT status = length > 0xffff ? HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER) : IStream_Write(stream, &stored, sizeof stored);
	return FAILED(status) ? status : IStream_Write(stream, text, length * sizeof *text);
}
