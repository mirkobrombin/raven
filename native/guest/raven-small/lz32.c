/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven lz32 component: files packed one by one with COMPRESS, as old setups ship them, read as if they were plain. The handle of a plain file is its
 * own file handle; that of a packed one is a small number above LZ_FIRST. */
#include <windows.h>
#include <lzexpand.h>

#define EXPORT __declspec(dllexport)

enum { LZ_FIRST = 0x400, LZ_FILES = 64, WINDOW = 4096, BLOCK = 2048 };
enum { PACKED_PLAIN, PACKED_TURNED, PACKED_WINDOW };

typedef struct {
	HANDLE file;
	int method;
	DWORD start, size;
	LONG place;
	/* What the unpacking has come to: the bytes of the last window, the flags of the next items and a copy that is under way. */
	DWORD done;
	BYTE window[WINDOW], block[BLOCK];
	DWORD at, flags, copy_from, copy_left, block_at, block_size;
} packed;

static packed *files[LZ_FILES];
static SRWLOCK lock = SRWLOCK_INIT;

static packed *packed_of(INT handle)
{
	return handle >= LZ_FIRST && handle < LZ_FIRST + LZ_FILES ? files[handle - LZ_FIRST] : NULL;
}

static BOOL read_byte(packed *self, BYTE *out)
{
	if (self->block_at == self->block_size) {
		self->block_at = 0;
		if (!ReadFile(self->file, self->block, BLOCK, &self->block_size, NULL) || !self->block_size) {
			self->block_size = 0;
			return FALSE;
		}
	}
	*out = self->block[self->block_at++];
	return TRUE;
}

static BOOL rewind(packed *self)
{
	int index;
	for (index = 0; index < WINDOW; ++index)
		self->window[index] = ' ';
	self->at = WINDOW - 16;
	self->done = self->flags = self->copy_left = self->block_at = self->block_size = 0;
	return SetFilePointer(self->file, (LONG)self->start, NULL, FILE_BEGIN) != INVALID_SET_FILE_POINTER;
}

/* The next byte of the file as it was. Eight items share a byte of flags: a set one is a byte, a clear one a place and a length in the window. */
static BOOL next_byte(packed *self, BYTE *out)
{
	BYTE first, second;
	if (self->method != PACKED_WINDOW) {
		if (!read_byte(self, out))
			return FALSE;
		if (self->method == PACKED_TURNED)
			*out ^= 0xff;
		++self->done;
		return TRUE;
	}
	if (!self->copy_left) {
		if (!(self->flags & 0x100)) {
			if (!read_byte(self, &first))
				return FALSE;
			self->flags = first | 0xff00;
		}
		if (self->flags & 1) {
			if (!read_byte(self, &first))
				return FALSE;
			self->flags >>= 1;
			*out = self->window[self->at] = first;
			self->at = (self->at + 1) % WINDOW;
			++self->done;
			return TRUE;
		}
		if (!read_byte(self, &first) || !read_byte(self, &second))
			return FALSE;
		self->flags >>= 1;
		self->copy_from = first | (second & 0xf0) << 4;
		self->copy_left = (second & 15) + 3;
	}
	*out = self->window[self->at] = self->window[self->copy_from];
	self->at = (self->at + 1) % WINDOW;
	self->copy_from = (self->copy_from + 1) % WINDOW;
	--self->copy_left;
	++self->done;
	return TRUE;
}

/* Both kinds of header: "SZDD" with the last letter of the name and the size, and "KWAJ" with what its flags say is there. */
static INT describe(HANDLE file, packed *out, char *last)
{
	static const BYTE common[] = {'S', 'Z', 'D', 'D', 0x88, 0xf0, 0x27, 0x33, 'A'}, later[] = {'K', 'W', 'A', 'J', 0x88, 0xf0, 0x27, 0xd1};
	BYTE head[18];
	DWORD got = 0, size, place;
	int index;
	for (index = 0; index < 18; ++index)
		head[index] = 0;
	SetFilePointer(file, 0, NULL, FILE_BEGIN);
	if (!ReadFile(file, head, sizeof head, &got, NULL))
		return LZERROR_BADINHANDLE;
	for (index = 0; index < 9 && head[index] == common[index]; ++index)
		;
	if (index == 9 && got >= 14) {
		*last = (char)head[9];
		out->method = PACKED_WINDOW;
		out->start = 14;
		out->size = head[10] | head[11] << 8 | head[12] << 16 | (DWORD)head[13] << 24;
		return 1;
	}
	for (index = 0; index < 8 && head[index] == later[index]; ++index)
		;
	if (index != 8 || got < 14)
		return 0;
	*last = 0;
	out->method = head[8] | head[9] << 8;
	out->start = head[10] | head[11] << 8;
	size = GetFileSize(file, NULL);
	place = out->start;
	if (out->method > PACKED_WINDOW)
		return LZERROR_UNKNOWNALG;
	if (head[12] & 1 && got >= 18)
		out->size = head[14] | head[15] << 8 | head[16] << 16 | (DWORD)head[17] << 24;
	else if (out->method != PACKED_WINDOW)
		out->size = size > place ? size - place : 0;
	else
		out->size = MAXLONG;
	return 1;
}

static void forget(void *memory, SIZE_T size)
{
	volatile BYTE *bytes = memory;
	while (size--)
		*bytes++ = 0;
}

EXPORT INT WINAPI LZInit(INT handle)
{
	packed about, *made;
	char last;
	INT status, index;
	forget(&about, sizeof about);
	status = describe((HANDLE)(INT_PTR)handle, &about, &last);
	if (status < 0)
		return status;
	SetFilePointer((HANDLE)(INT_PTR)handle, 0, NULL, FILE_BEGIN);
	if (!status)
		return handle;
	if (!(made = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *made)))
		return LZERROR_GLOBALLOC;
	made->file = (HANDLE)(INT_PTR)handle;
	made->method = about.method;
	made->start = about.start;
	made->size = about.size;
	rewind(made);
	AcquireSRWLockExclusive(&lock);
	for (index = 0; index < LZ_FILES && files[index]; ++index)
		;
	if (index < LZ_FILES)
		files[index] = made;
	ReleaseSRWLockExclusive(&lock);
	if (index == LZ_FILES) {
		HeapFree(GetProcessHeap(), 0, made);
		return LZERROR_GLOBALLOC;
	}
	return LZ_FIRST + index;
}

EXPORT INT WINAPI LZStart(void) { return 1; }
EXPORT void WINAPI LZDone(void) {}

EXPORT void WINAPI LZClose(INT handle)
{
	packed *const self = packed_of(handle);
	if (!self) {
		CloseHandle((HANDLE)(INT_PTR)handle);
		return;
	}
	files[handle - LZ_FIRST] = NULL;
	CloseHandle(self->file);
	HeapFree(GetProcessHeap(), 0, self);
}

EXPORT INT WINAPI LZRead(INT handle, LPSTR buffer, INT count)
{
	packed *const self = packed_of(handle);
	DWORD got = 0;
	BYTE byte;
	INT done = 0;
	if (count < 0)
		return LZERROR_BADVALUE;
	if (!self)
		return ReadFile((HANDLE)(INT_PTR)handle, buffer, (DWORD)count, &got, NULL) ? (INT)got : LZERROR_BADINHANDLE;
	if ((DWORD)self->place < self->done && !rewind(self))
		return LZERROR_READ;
	while (self->done < (DWORD)self->place)
		if (!next_byte(self, &byte))
			return LZERROR_READ;
	while (done < count && self->done < self->size && next_byte(self, &byte))
		buffer[done++] = (char)byte;
	self->place += done;
	return done;
}

EXPORT LONG WINAPI LZSeek(INT handle, LONG by, INT from)
{
	packed *const self = packed_of(handle);
	LONG wanted;
	if (!self) {
		const DWORD place = SetFilePointer((HANDLE)(INT_PTR)handle, by, NULL, (DWORD)from);
		return place == INVALID_SET_FILE_POINTER ? LZERROR_BADINHANDLE : (LONG)place;
	}
	wanted = by + (from == 1 ? self->place : from == 2 ? (LONG)self->size : 0);
	if (wanted < 0 || (DWORD)wanted > self->size)
		return LZERROR_BADVALUE;
	return self->place = wanted;
}

EXPORT LONG WINAPI LZCopy(INT from, INT to)
{
	packed *const self = packed_of(to);
	const HANDLE out = self ? self->file : (HANDLE)(INT_PTR)to;
	INT source = packed_of(from) ? from : LZInit(from);
	char block[BLOCK];
	LONG all = 0;
	INT got;
	FILETIME time;
	if (source < 0)
		return source;
	while ((got = LZRead(source, block, sizeof block)) > 0) {
		DWORD put = 0;
		if (!WriteFile(out, block, (DWORD)got, &put, NULL) || put != (DWORD)got) {
			all = LZERROR_WRITE;
			break;
		}
		all += got;
	}
	if (got < 0)
		all = got;
	if (GetFileTime(packed_of(source) ? packed_of(source)->file : (HANDLE)(INT_PTR)source, NULL, NULL, &time))
		SetFileTime(out, NULL, NULL, &time);
	/* The handle made here goes; the program's own file stays open. */
	if (source != from) {
		packed *const own = packed_of(source);
		files[source - LZ_FIRST] = NULL;
		HeapFree(GetProcessHeap(), 0, own);
	}
	return all;
}

EXPORT LONG WINAPI CopyLZFile(INT from, INT to) { return LZCopy(from, to); }

/* COMPRESS puts an underscore for the last letter of the kind of a file; the header keeps the letter. */
static INT expanded_name(HANDLE file, char *last)
{
	packed about;
	INT status;
	forget(&about, sizeof about);
	*last = 0;
	if (file == INVALID_HANDLE_VALUE)
		return LZERROR_BADVALUE;
	status = describe(file, &about, last);
	CloseHandle(file);
	return status < 0 ? status : 1;
}

EXPORT INT WINAPI GetExpandedNameA(LPSTR source, LPSTR out)
{
	char last;
	const INT status = expanded_name(CreateFileA(source, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL), &last);
	int size;
	if (status < 0)
		return status;
	lstrcpyA(out, source);
	size = lstrlenA(out);
	if (size && out[size - 1] == '_')
		out[size - 1] = last;
	return 1;
}

EXPORT INT WINAPI GetExpandedNameW(LPWSTR source, LPWSTR out)
{
	char last;
	const INT status = expanded_name(CreateFileW(source, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL), &last);
	int size;
	if (status < 0)
		return status;
	lstrcpyW(out, source);
	size = lstrlenW(out);
	if (size && out[size - 1] == '_')
		out[size - 1] = (unsigned char)last;
	return 1;
}

/* A file goes by its own name or by the one COMPRESS gave it, with an underscore at its end. */
static BOOL packed_name(const WCHAR *name, WCHAR *out)
{
	const int size = lstrlenW(name);
	int dot = size;
	if (size + 3 > MAX_PATH)
		return FALSE;
	lstrcpyW(out, name);
	while (dot && name[dot - 1] != '.' && name[dot - 1] != '\\' && name[dot - 1] != '/' && name[dot - 1] != ':')
		--dot;
	if (!dot || name[dot - 1] != '.')
		lstrcatW(out, L"._");
	else if (size - dot >= 3)
		out[size - 1] = '_';
	else
		lstrcatW(out, L"_");
	return TRUE;
}

EXPORT INT WINAPI LZOpenFileW(LPWSTR name, LPOFSTRUCT about, WORD style)
{
	const DWORD mode = style & 3, sharing = style & 0x70;
	const DWORD access = mode == OF_READ ? GENERIC_READ : mode == OF_WRITE ? GENERIC_WRITE : GENERIC_READ | GENERIC_WRITE;
	const DWORD share = sharing == OF_SHARE_EXCLUSIVE ? 0 : sharing == OF_SHARE_DENY_WRITE ? FILE_SHARE_READ : sharing == OF_SHARE_DENY_READ ? FILE_SHARE_WRITE :
		FILE_SHARE_READ | FILE_SHARE_WRITE;
	const BOOL create = (style & OF_CREATE) != 0;
	WCHAR other[MAX_PATH];
	HANDLE file;
	if (style & OF_DELETE)
		return DeleteFileW(name) ? 1 : LZERROR_BADINHANDLE;
	file = CreateFileW(name, create ? GENERIC_READ | GENERIC_WRITE : access, share, NULL, create ? CREATE_ALWAYS : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE && !create && mode == OF_READ && GetLastError() == ERROR_FILE_NOT_FOUND && packed_name(name, other))
		file = CreateFileW(other, access, share, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (about) {
		WCHAR whole[MAX_PATH] = L"";
		forget(about, sizeof *about);
		about->cBytes = sizeof *about;
		about->fFixedDisk = 1;
		about->nErrCode = file == INVALID_HANDLE_VALUE ? (WORD)GetLastError() : 0;
		if (GetFullPathNameW(name, MAX_PATH, whole, NULL) < MAX_PATH)
			WideCharToMultiByte(CP_ACP, 0, whole, -1, about->szPathName, sizeof about->szPathName, NULL, NULL);
	}
	if (file == INVALID_HANDLE_VALUE)
		return LZERROR_BADINHANDLE;
	if (style & OF_EXIST) {
		CloseHandle(file);
		return 1;
	}
	if (!create && mode == OF_READ) {
		const INT handle = LZInit((INT)(INT_PTR)file);
		if (handle < 0)
			CloseHandle(file);
		return handle;
	}
	return (INT)(INT_PTR)file;
}

EXPORT INT WINAPI LZOpenFileA(LPSTR name, LPOFSTRUCT about, WORD style)
{
	WCHAR wide[MAX_PATH];
	return MultiByteToWideChar(CP_ACP, 0, name, -1, wide, MAX_PATH) ? LZOpenFileW(wide, about, style) : LZERROR_BADINHANDLE;
}

/* Two names kernel32 calls by itself. */
EXPORT INT WINAPI LZCreateFileW(LPWSTR name, DWORD access, DWORD share, DWORD creation, LPWSTR out)
{
	const HANDLE file = CreateFileW(name, access, share, NULL, creation, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return LZERROR_BADINHANDLE;
	if (out)
		lstrcpyW(out, name);
	return LZInit((INT)(INT_PTR)file);
}

EXPORT void WINAPI LZCloseFile(INT handle) { LZClose(handle); }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	return TRUE;
}
