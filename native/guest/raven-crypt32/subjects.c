/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "crypt_private.h"
#include <wintrust.h>
#include <mssip.h>

/* The kinds of files that can be signed. A program registers a library for a kind of its own, and the calls here hand each question over to
 * the library of the kind that the subject names. Programs for Windows are read here. */

#define KINDS_KEY L"Software\\Microsoft\\Cryptography\\OID\\EncodingType 0\\"
#define PATH_ROOM 1024

enum { CALL_GET, CALL_PUT, CALL_CREATE, CALL_VERIFY, CALL_REMOVE, CALL_IS_MINE, CALL_IS_MINE_BY_NAME, CALL_CAPABILITIES, CALL_COUNT };

static const WCHAR *const calls[CALL_COUNT] = {L"CryptSIPDllGetSignedDataMsg", L"CryptSIPDllPutSignedDataMsg", L"CryptSIPDllCreateIndirectData",
	L"CryptSIPDllVerifyIndirectData", L"CryptSIPDllRemoveSignedDataMsg", L"CryptSIPDllIsMyFileType", L"CryptSIPDllIsMyFileType2", L"CryptSIPDllGetCaps"};

static const GUID kind_program = {0xc689aab8, 0x8e78, 0x11d0, {0x8c, 0x47, 0x00, 0xc0, 0x4f, 0xc2, 0x95, 0xee}};
static const GUID kind_cabinet = {0xc689aaba, 0x8e78, 0x11d0, {0x8c, 0x47, 0x00, 0xc0, 0x4f, 0xc2, 0x95, 0xee}};
static const GUID kind_flat = {0xde351a42, 0x8e59, 0x11d0, {0x8c, 0x47, 0x00, 0xc0, 0x4f, 0xc2, 0x95, 0xee}};

static BOOL refuse(DWORD error)
{
	SetLastError(error);
	return FALSE;
}

static void kind_key(WCHAR *path, int call, const GUID *kind)
{
	WCHAR *const end = path + wsprintfW(path, L"%s%s\\", KINDS_KEY, calls[call]);
	wsprintfW(end, L"{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", kind->Data1, kind->Data2, kind->Data3, kind->Data4[0], kind->Data4[1],
		kind->Data4[2], kind->Data4[3], kind->Data4[4], kind->Data4[5], kind->Data4[6], kind->Data4[7]);
}

static BOOL put_text(HKEY key, const WCHAR *name, const WCHAR *text)
{
	const LSTATUS status = RegSetValueExW(key, name, 0, REG_SZ, (const BYTE *)text, (lstrlenW(text) + 1) * sizeof(WCHAR));
	return !status || refuse(status);
}

/* The function under a key: its library stays loaded, as calls to it may come at any time. */
static FARPROC function_under(const WCHAR *path)
{
	WCHAR library[MAX_PATH], wide[256];
	char name[256];
	DWORD library_size = sizeof library, name_size = sizeof wide;
	HMODULE module;
	if (RegGetValueW(HKEY_LOCAL_MACHINE, path, L"Dll", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, NULL, library, &library_size) ||
		RegGetValueW(HKEY_LOCAL_MACHINE, path, L"FuncName", RRF_RT_REG_SZ, NULL, wide, &name_size) ||
		!WideCharToMultiByte(CP_ACP, 0, wide, -1, name, sizeof name, NULL, NULL))
		return NULL;
	if (!(module = GetModuleHandleW(library)))
		module = LoadLibraryW(library);
	return module ? GetProcAddress(module, name) : NULL;
}

static FARPROC function_for(int call, const GUID *kind)
{
	WCHAR path[PATH_ROOM];
	kind_key(path, call, kind);
	return function_under(path);
}

/* ---- programs ---- */

static BOOL read_at(HANDLE file, LONGLONG offset, void *data, DWORD size)
{
	OVERLAPPED place = {0};
	DWORD done = 0;
	place.Offset = (DWORD)offset;
	place.OffsetHigh = (DWORD)(offset >> 32);
	return ReadFile(file, data, size, &done, &place) && done == size;
}
