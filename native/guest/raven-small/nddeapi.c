/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* nddeapi.dll: conversations between programs of several machines, which Windows Vista took away. Its functions say that no such service runs. */
#include "absent.h"

/* What each function answers without the service, and the one text there is for it. */
#define NDDE_NOT_IMPLEMENTED 14
#define NDDE_BUF_TOO_SMALL 2

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved) { return TRUE; }

#define BOTH(name, words) ANSWER(UINT, name##A, words, NDDE_NOT_IMPLEMENTED) ANSWER(UINT, name##W, words, NDDE_NOT_IMPLEMENTED)
BOTH(NDdeShareAdd, 5)
BOTH(NDdeShareDel, 3)
BOTH(NDdeShareEnum, 6)
BOTH(NDdeShareGetInfo, 7)
BOTH(NDdeShareSetInfo, 6)
BOTH(NDdeGetShareSecurity, 6)
BOTH(NDdeSetShareSecurity, 4)
BOTH(NDdeGetTrustedShare, 5)
BOTH(NDdeSetTrustedShare, 3)
BOTH(NDdeTrustedShareEnum, 6)

EXPORT UINT WINAPI NDdeGetErrorStringA(UINT error, char *out, DWORD size)
{
	static const char text[] = "Network DDE is not available.";
	if (!out || size < sizeof text)
		return NDDE_BUF_TOO_SMALL;
	lstrcpyA(out, text);
	return 0;
}

EXPORT UINT WINAPI NDdeGetErrorStringW(UINT error, WCHAR *out, DWORD size)
{
	static const WCHAR text[] = L"Network DDE is not available.";
	if (!out || size < ARRAYSIZE(text))
		return NDDE_BUF_TOO_SMALL;
	lstrcpyW(out, text);
	return 0;
}

/* A name of a share has no equals sign nor backslash and at most 64 letters. */
EXPORT BOOL WINAPI NDdeIsValidShareNameW(const WCHAR *name)
{
	int length = 0;
	if (!name)
		return FALSE;
	for (; name[length]; ++length)
		if (name[length] == '=' || name[length] == '\\' || length >= 64)
			return FALSE;
	return length > 0;
}

EXPORT BOOL WINAPI NDdeIsValidShareNameA(const char *name)
{
	WCHAR wide[80];
	return name && MultiByteToWideChar(CP_ACP, 0, name, -1, wide, ARRAYSIZE(wide)) && NDdeIsValidShareNameW(wide);
}

EXPORT BOOL WINAPI NDdeIsValidAppTopicListW(const WCHAR *list)
{
	int bars = 0;
	for (; list && *list; ++list)
		bars += *list == '|';
	return bars == 1;
}

EXPORT BOOL WINAPI NDdeIsValidAppTopicListA(const char *list)
{
	int bars = 0;
	for (; list && *list; ++list)
		bars += *list == '|';
	return bars == 1;
}
