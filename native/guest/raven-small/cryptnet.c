/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* cryptnet.dll: certificates, lists of revoked ones and other objects taken from the addresses that certificates name. */
#define CERT_REVOCATION_PARA_HAS_EXTRA_FIELDS
#include <windows.h>
#include <wincrypt.h>
#include <wininet.h>

#define EXPORT __declspec(dllexport)
#define CONNECT_TIME 15000
#define LARGEST 0x4000000
#define ADDRESSES 16

static void *grab(SIZE_T size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }
static void drop(void *memory)
{
	if (memory)
		HeapFree(GetProcessHeap(), 0, memory);
}
static BOOL refuse(DWORD error)
{
	SetLastError(error);
	return FALSE;
}

/* ---- The bytes behind an address ---- */

typedef struct {
	BYTE *bytes;
	DWORD size, room;
} content;

static BOOL put(content *to, const void *bytes, DWORD size)
{
	if (to->size + size > to->room) {
		const DWORD room = 2 * (to->size + size) + 4096;
		BYTE *const grown = to->bytes ? HeapReAlloc(GetProcessHeap(), 0, to->bytes, room) : grab(room);
		if (!grown || room > LARGEST)
			return refuse(ERROR_NOT_ENOUGH_MEMORY);
		to->bytes = grown;
		to->room = room;
	}
	CopyMemory(to->bytes + to->size, bytes, size);
	to->size += size;
	return TRUE;
}

static BOOL starts(const WCHAR *text, const WCHAR *with)
{
	const int length = lstrlenW(with);
	return lstrlenW(text) >= length && CompareStringOrdinal(text, length, with, length, TRUE) == CSTR_EQUAL;
}

static BOOL read_file(const WCHAR *path, content *out)
{
	const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	BYTE part[4096];
	DWORD got;
	BOOL read;
	if (file == INVALID_HANDLE_VALUE)
		return FALSE;
	while ((read = ReadFile(file, part, sizeof part, &got, NULL)) && got && (read = put(out, part, got)))
		;
	CloseHandle(file);
	return read;
}
