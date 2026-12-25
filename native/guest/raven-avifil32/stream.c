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

EXPORT HRESULT WINAPI AVIFileGetStream(PAVIFILE file, PAVISTREAM *out, DWORD type, LONG number)
{
	return file ? file->lpVtbl->GetStream(file, out, type, number) : AVIERR_BADHANDLE;
}
EXPORT HRESULT WINAPI AVIFileCreateStreamW(PAVIFILE file, PAVISTREAM *out, AVISTREAMINFOW *info)
{
	return file ? file->lpVtbl->CreateStream(file, out, info) : AVIERR_BADHANDLE;
}

static void widen_info(const AVISTREAMINFOA *info, AVISTREAMINFOW *wide)
{
	CopyMemory(wide, info, FIELD_OFFSET(AVISTREAMINFOA, szName));
	MultiByteToWideChar(CP_ACP, 0, info->szName, -1, wide->szName, ARRAYSIZE(wide->szName));
}

EXPORT HRESULT WINAPI AVIFileCreateStreamA(PAVIFILE file, PAVISTREAM *out, AVISTREAMINFOA *info)
{
	AVISTREAMINFOW wide;
	if (!info)
		return AVIERR_BADPARAM;
	widen_info(info, &wide);
	return AVIFileCreateStreamW(file, out, &wide);
}

EXPORT HRESULT WINAPI AVIFileWriteData(PAVIFILE file, DWORD id, LPVOID bytes, LONG size) { return file ? file->lpVtbl->WriteData(file, id, bytes, size) : AVIERR_BADHANDLE; }
EXPORT HRESULT WINAPI AVIFileReadData(PAVIFILE file, DWORD id, LPVOID bytes, LONG *size) { return file ? file->lpVtbl->ReadData(file, id, bytes, size) : AVIERR_BADHANDLE; }
EXPORT HRESULT WINAPI AVIFileEndRecord(PAVIFILE file) { return file ? file->lpVtbl->EndRecord(file) : AVIERR_BADHANDLE; }

/* ---- Streams ---- */

EXPORT HRESULT WINAPI AVIStreamOpenFromFileW(PAVISTREAM *out, LPCWSTR path, DWORD type, LONG number, UINT mode, CLSID *handler)
{
	IAVIFile *file;
	HRESULT status;
	if (!out)
		return AVIERR_BADPARAM;
	*out = NULL;
	if (FAILED(status = AVIFileOpenW(&file, path, mode, handler)))
		return status;
	status = file->lpVtbl->GetStream(file, out, type, number);
	IAVIFile_Release(file);
	return status;
}

EXPORT HRESULT WINAPI AVIStreamOpenFromFileA(PAVISTREAM *out, LPCSTR path, DWORD type, LONG number, UINT mode, CLSID *handler)
{
	WCHAR wide[MAX_PATH];
	if (!path || !MultiByteToWideChar(CP_ACP, 0, path, -1, wide, MAX_PATH))
		return AVIERR_BADPARAM;
	return AVIStreamOpenFromFileW(out, wide, type, number, mode, handler);
}

EXPORT HRESULT WINAPI AVIStreamCreate(PAVISTREAM *out, LONG one, LONG other, CLSID *handler)
{
	HRESULT status;
	if (!out)
		return AVIERR_BADPARAM;
	*out = NULL;
	if (!handler)
		return AVIERR_UNSUPPORTED;
	if (FAILED(status = CoCreateInstance(handler, NULL, CLSCTX_INPROC_SERVER, &IID_IAVIStream, (void **)out)))
		return status;
	if (FAILED(status = (*out)->lpVtbl->Create(*out, one, other))) {
		IAVIStream_Release(*out);
		*out = NULL;
	}
	return status;
}

EXPORT ULONG WINAPI AVIStreamAddRef(PAVISTREAM stream) { return stream ? IAVIStream_AddRef(stream) : 0; }
EXPORT ULONG WINAPI AVIStreamRelease(PAVISTREAM stream) { return stream ? IAVIStream_Release(stream) : 0; }
EXPORT HRESULT WINAPI AVIStreamInfoW(PAVISTREAM stream, LPAVISTREAMINFOW info, LONG size)
{
	return stream ? stream->lpVtbl->Info(stream, info, size) : AVIERR_BADHANDLE;
}

EXPORT HRESULT WINAPI AVIStreamInfoA(PAVISTREAM stream, LPAVISTREAMINFOA info, LONG size)
{
	AVISTREAMINFOW wide;
	HRESULT status;
	if (!stream)
		return AVIERR_BADHANDLE;
	if (!info || size < (LONG)sizeof *info)
		return AVIERR_BADSIZE;
	if (FAILED(status = stream->lpVtbl->Info(stream, &wide, sizeof wide)))
		return status;
	CopyMemory(info, &wide, FIELD_OFFSET(AVISTREAMINFOA, szName));
	WideCharToMultiByte(CP_ACP, 0, wide.szName, -1, info->szName, sizeof info->szName, NULL, NULL);
	return status;
}
