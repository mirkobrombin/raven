/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: the programs that are registered for lobbies, and those that run. */
#include "lobby.h"

enum { MOST_PLACES = 32 };

typedef struct {
	const WCHAR *value;
	SIZE_T at;
} field;

static const WCHAR all_programs[] = L"Software\\Microsoft\\DirectPlay8\\Applications";
static const field fields[] = {{L"ApplicationName", FIELD_OFFSET(DPL_PROGRAM_DESC, pwszApplicationName)},
	{L"CommandLine", FIELD_OFFSET(DPL_PROGRAM_DESC, pwszCommandLine)}, {L"CurrentDirectory", FIELD_OFFSET(DPL_PROGRAM_DESC, pwszCurrentDirectory)},
	{L"Description", FIELD_OFFSET(DPL_PROGRAM_DESC, pwszDescription)}, {L"ExecutableFilename", FIELD_OFFSET(DPL_PROGRAM_DESC, pwszExecutableFilename)},
	{L"ExecutablePath", FIELD_OFFSET(DPL_PROGRAM_DESC, pwszExecutablePath)}, {L"LauncherFilename", FIELD_OFFSET(DPL_PROGRAM_DESC, pwszLauncherFilename)},
	{L"LauncherPath", FIELD_OFFSET(DPL_PROGRAM_DESC, pwszLauncherPath)}};

/* ---- the registry ---- */

/* Programs of either width are in one list. */
static HKEY open_programs(BOOL writes)
{
	const REGSAM access = KEY_WOW64_32KEY | (writes ? KEY_ALL_ACCESS : KEY_READ);
	HKEY made;
	if (writes)
		return RegCreateKeyExW(HKEY_LOCAL_MACHINE, all_programs, 0, NULL, 0, access, NULL, &made, NULL) ? NULL : made;
	return RegOpenKeyExW(HKEY_LOCAL_MACHINE, all_programs, 0, access, &made) ? NULL : made;
}

HRESULT register_program(const DPL_PROGRAM_DESC *about)
{
	WCHAR name[40];
	HKEY all, one;
	DWORD index;
	LONG failed;
	if (!about || !about->pwszApplicationName || !about->pwszExecutableFilename)
		return DPNERR_INVALIDPOINTER;
	if (about->dwSize != sizeof *about || !StringFromGUID2(&about->guidApplication, name, 40))
		return DPNERR_INVALIDPARAM;
	if (!(all = open_programs(TRUE)))
		return DPNERR_NOTALLOWED;
	failed = RegCreateKeyExW(all, name, 0, NULL, 0, KEY_SET_VALUE | KEY_WOW64_32KEY, NULL, &one, NULL);
	RegCloseKey(all);
	if (failed)
		return DPNERR_NOTALLOWED;
	for (index = 0; index < sizeof fields / sizeof *fields && !failed; ++index) {
		const WCHAR *const text = *(WCHAR *const *)((const BYTE *)about + fields[index].at);
		failed = RegSetValueExW(one, fields[index].value, 0, REG_SZ, (const BYTE *)(text ? text : L""), text ? text_size(text) : sizeof(WCHAR));
	}
	RegCloseKey(one);
	return failed ? DPNERR_NOTALLOWED : DPN_OK;
}

HRESULT forget_program(const GUID *application)
{
	const HKEY all = open_programs(TRUE);
	WCHAR name[40];
	LONG failed;
	if (!all)
		return DPNERR_NOTREGISTERED;
	StringFromGUID2(application, name, 40);
	failed = RegDeleteKeyW(all, name);
	RegCloseKey(all);
	return failed ? DPNERR_NOTREGISTERED : DPN_OK;
}

static WCHAR *read_field(const GUID *application, const WCHAR *value)
{
	const HKEY all = open_programs(FALSE);
	WCHAR name[40], *text = NULL;
	DWORD size = 0;
	StringFromGUID2(application, name, 40);
	if (all && !RegGetValueW(all, name, value, RRF_RT_REG_SZ | RRF_SUBKEY_WOW6432KEY, NULL, NULL, &size) && size > sizeof *text && (text = make_room(size)) &&
		RegGetValueW(all, name, value, RRF_RT_REG_SZ | RRF_SUBKEY_WOW6432KEY, NULL, text, &size)) {
		give_back(text);
		text = NULL;
	}
	if (all)
		RegCloseKey(all);
	return text;
}

/* ---- programs that run ---- */

static void name_place(WCHAR out[MAX_PATH + 40], const WCHAR *before, const WCHAR *file, DWORD index)
{
	WCHAR low[MAX_PATH];
	lstrcpynW(low, file, MAX_PATH);
	CharLowerW(low);
	wsprintfW(out, L"%sdplobby8-%s-%u", before, low, index);
}

static const WCHAR pipes[] = L"\\\\.\\pipe\\";
