/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The functions programs call on files and streams, whoever made them. */
#include "avi.h"

#define MULTIMEDIA_CLASS(number) {number, 0, 0, {0xC0, 0, 0, 0, 0, 0, 0, 0x46}}

static const CLSID avi_class = MULTIMEDIA_CLASS(0x00020000), wave_class = MULTIMEDIA_CLASS(0x00020003);

EXPORT void WINAPI AVIFileInit(void) { CoInitialize(NULL); }
EXPORT void WINAPI AVIFileExit(void) { CoUninitialize(); }

/* ---- Files ---- */

/* The class the registry names for the extension of a file. */
static BOOL class_of(const WCHAR *path, CLSID *found)
{
	WCHAR key[80] = L"AVIFile\\Extensions\\", text[64];
	const WCHAR *extension = NULL;
	DWORD size = sizeof text;
	for (const WCHAR *at = path; *at; ++at)
		extension = *at == L'.' ? at + 1 : *at == L'\\' || *at == L'/' ? NULL : extension;
	if (!extension || !*extension || lstrlenW(extension) > 16)
		return FALSE;
	lstrcatW(key, extension);
	return !RegGetValueW(HKEY_CLASSES_ROOT, key, NULL, RRF_RT_REG_SZ, NULL, text, &size) && SUCCEEDED(CLSIDFromString(text, found));
}

static BOOL ends_in_wave(const WCHAR *path)
{
	const int length = lstrlenW(path);
	return length > 4 && !lstrcmpiW(path + length - 4, L".wav");
}

EXPORT HRESULT WINAPI AVIFileOpenW(PAVIFILE *out, LPCWSTR path, UINT mode, LPCLSID handler)
{
	CLSID class = avi_class;
	IPersistFile *saved;
	HRESULT status;
	if (!out || !path)
		return AVIERR_BADPARAM;
	*out = NULL;
	if (handler)
		class = *handler;
	else if (!class_of(path, &class) && ends_in_wave(path))
		class = wave_class;
	/* What a file is shows from its first bytes; the class only matters for a new one. */
	if (IsEqualCLSID(&class, &avi_class) || IsEqualCLSID(&class, &wave_class))
		return open_file(path, mode, IsEqualCLSID(&class, &wave_class), out);
	if (FAILED(status = CoCreateInstance(&class, NULL, CLSCTX_INPROC_SERVER, &IID_IAVIFile, (void **)out)))
		return status;
	if (SUCCEEDED(status = IAVIFile_QueryInterface(*out, &IID_IPersistFile, (void **)&saved))) {
		status = IPersistFile_Load(saved, path, mode);
		IPersistFile_Release(saved);
	}
	if (FAILED(status)) {
		IAVIFile_Release(*out);
		*out = NULL;
	}
	return status;
}

EXPORT HRESULT WINAPI AVIFileOpenA(PAVIFILE *out, LPCSTR path, UINT mode, LPCLSID handler)
{
	WCHAR wide[MAX_PATH];
	if (!path || !MultiByteToWideChar(CP_ACP, 0, path, -1, wide, MAX_PATH))
		return AVIERR_BADPARAM;
	return AVIFileOpenW(out, wide, mode, handler);
}

EXPORT ULONG WINAPI AVIFileAddRef(PAVIFILE file) { return file ? IAVIFile_AddRef(file) : 0; }
EXPORT ULONG WINAPI AVIFileRelease(PAVIFILE file) { return file ? IAVIFile_Release(file) : 0; }
EXPORT HRESULT WINAPI AVIFileInfoW(PAVIFILE file, LPAVIFILEINFOW info, LONG size) { return file ? file->lpVtbl->Info(file, info, size) : AVIERR_BADHANDLE; }

EXPORT HRESULT WINAPI AVIFileInfoA(PAVIFILE file, LPAVIFILEINFOA info, LONG size)
{
	AVIFILEINFOW wide;
	HRESULT status;
	if (!file)
		return AVIERR_BADHANDLE;
	if (!info || size < (LONG)sizeof *info)
		return AVIERR_BADSIZE;
	if (FAILED(status = file->lpVtbl->Info(file, &wide, sizeof wide)))
		return status;
	CopyMemory(info, &wide, FIELD_OFFSET(AVIFILEINFOA, szFileType));
	WideCharToMultiByte(CP_ACP, 0, wide.szFileType, -1, info->szFileType, sizeof info->szFileType, NULL, NULL);
	return status;
}
