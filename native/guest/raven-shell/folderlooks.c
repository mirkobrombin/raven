/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: how a folder looks, which its hidden desktop.ini tells. */
#include "items.h"

static const WCHAR section[] = L".ShellClassInfo";

/* A text of the file; FALSE when it has no such entry, which is not the same as an empty one. */
static BOOL entry(const WCHAR *file, const WCHAR *name, WCHAR *out, DWORD room)
{
	static const WCHAR missing[] = L"\x1";
	GetPrivateProfileStringW(section, name, missing, out, room, file);
	return lstrcmpW(out, missing) != 0;
}

static void give(const WCHAR *text, WCHAR *out, DWORD room)
{
	if (out && room)
		lstrcpynW(out, text, room);
}

static DWORD read_looks(SHFOLDERCUSTOMSETTINGS *looks, const WCHAR *file)
{
	WCHAR text[MAX_PATH + 16];
	DWORD found = 0;
	if (looks->dwMask & FCSM_INFOTIP && entry(file, L"InfoTip", text, ARRAYSIZE(text))) {
		give(text, looks->pszInfoTip, looks->cchInfoTip);
		found |= FCSM_INFOTIP;
	}
	if (looks->dwMask & FCSM_LOGO && entry(file, L"Logo", text, ARRAYSIZE(text))) {
		give(text, looks->pszLogo, looks->cchLogo);
		found |= FCSM_LOGO;
	}
	if (looks->dwMask & FCSM_CLSID && looks->pclsid && (entry(file, L"CLSID2", text, ARRAYSIZE(text)) || entry(file, L"CLSID", text, ARRAYSIZE(text))) &&
		SUCCEEDED(SHCLSIDFromString(text, looks->pclsid)))
		found |= FCSM_CLSID;
	if (looks->dwMask & FCSM_FLAGS && entry(file, L"Flags", text, ARRAYSIZE(text))) {
		looks->dwFlags = StrToIntW(text);
		found |= FCSM_FLAGS;
	}
	if (looks->dwMask & FCSM_ICONFILE) {
		/* The older form has the number of the icon apart. */
		if (entry(file, L"IconResource", text, ARRAYSIZE(text))) {
			looks->iIconIndex = PathParseIconLocationW(text);
			found |= FCSM_ICONFILE;
		} else if (entry(file, L"IconFile", text, ARRAYSIZE(text))) {
			looks->iIconIndex = GetPrivateProfileIntW(section, L"IconIndex", 0, file);
			found |= FCSM_ICONFILE;
		}
		WCHAR path[MAX_PATH];
		if (found & FCSM_ICONFILE && ExpandEnvironmentStringsW(text, path, ARRAYSIZE(path)))
			give(path, looks->pszIconFile, looks->cchIconFile);
	}
	return found;
}

/* No text takes the entry away; an empty one stays as an empty entry. Only a forced write changes an entry the file has. */
static BOOL set_entry(const WCHAR *file, const WCHAR *name, const WCHAR *text, BOOL forced)
{
	WCHAR before[MAX_PATH + 16];
	return (!forced && entry(file, name, before, ARRAYSIZE(before))) || WritePrivateProfileStringW(section, name, text, file);
}

static BOOL write_looks(const SHFOLDERCUSTOMSETTINGS *looks, const WCHAR *file, BOOL forced)
{
	WCHAR text[MAX_PATH + 16];
	BOOL done = TRUE;
	if (looks->dwMask & FCSM_CLSID) {
		if (looks->pclsid)
			StringFromGUID2(looks->pclsid, text, ARRAYSIZE(text));
		done &= set_entry(file, L"CLSID2", looks->pclsid ? text : NULL, forced);
	}
	if (looks->dwMask & FCSM_FLAGS) {
		wsprintfW(text, L"%d", looks->dwFlags);
		done &= set_entry(file, L"Flags", text, forced);
	}
	if (looks->dwMask & FCSM_LOGO)
		done &= set_entry(file, L"Logo", looks->pszLogo, forced);
	if (looks->dwMask & FCSM_INFOTIP)
		done &= set_entry(file, L"InfoTip", looks->pszInfoTip, forced);
	if (looks->dwMask & FCSM_ICONFILE) {
		if (looks->pszIconFile) {
			lstrcpynW(text, looks->pszIconFile, MAX_PATH);
			wsprintfW(text + lstrlenW(text), L",%d", looks->iIconIndex);
		}
		done &= set_entry(file, L"IconResource", looks->pszIconFile ? text : NULL, forced);
		if (forced && entry(file, L"IconFile", text, ARRAYSIZE(text))) {
			WritePrivateProfileStringW(section, L"IconFile", NULL, file);
			WritePrivateProfileStringW(section, L"IconIndex", NULL, file);
		}
	}
	return done;
}

/* A folder whose file counts is marked read-only, and the file is hidden from users. */
HRESULT WINAPI SHGetSetFolderCustomSettings(LPSHFOLDERCUSTOMSETTINGS looks, PCWSTR folder, DWORD how)
{
	WCHAR file[MAX_PATH];
	if (!looks || !folder || lstrlenW(folder) + 13 > MAX_PATH)
		return E_INVALIDARG;
	const DWORD attributes = GetFileAttributesW(folder);
	if (attributes == INVALID_FILE_ATTRIBUTES)
		return HRESULT_FROM_WIN32(GetLastError());
	join_path(file, ARRAYSIZE(file), folder, L"desktop.ini");
	const BOOL there = GetFileAttributesW(file) != INVALID_FILE_ATTRIBUTES;
	if (how == FCS_READ) {
		looks->dwMask = there ? read_looks(looks, file) : 0;
		return there ? S_OK : E_FAIL;
	}
	if (looks->dwMask) {
		if (!write_looks(looks, file, how == FCS_FORCEWRITE))
			return HRESULT_FROM_WIN32(GetLastError());
		const DWORD made = GetFileAttributesW(file);
		if (made != INVALID_FILE_ATTRIBUTES)
			SetFileAttributesW(file, (made & ~FILE_ATTRIBUTE_NORMAL) | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM);
	}
	if (!(attributes & FILE_ATTRIBUTE_READONLY))
		SetFileAttributesW(folder, attributes | FILE_ATTRIBUTE_READONLY);
	SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW, folder, NULL);
	return S_OK;
}
