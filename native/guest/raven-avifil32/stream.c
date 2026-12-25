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

EXPORT LONG WINAPI AVIStreamFindSample(PAVISTREAM stream, LONG position, LONG flags)
{
	return stream ? stream->lpVtbl->FindSample(stream, position, flags) : -1;
}
EXPORT HRESULT WINAPI AVIStreamReadFormat(PAVISTREAM stream, LONG position, LPVOID format, LONG *size)
{
	return stream ? stream->lpVtbl->ReadFormat(stream, position, format, size) : AVIERR_BADHANDLE;
}
EXPORT HRESULT WINAPI AVIStreamSetFormat(PAVISTREAM stream, LONG position, LPVOID format, LONG size)
{
	return stream ? stream->lpVtbl->SetFormat(stream, position, format, size) : AVIERR_BADHANDLE;
}
EXPORT HRESULT WINAPI AVIStreamReadData(PAVISTREAM stream, DWORD id, LPVOID bytes, LONG *size)
{
	return stream ? stream->lpVtbl->ReadData(stream, id, bytes, size) : AVIERR_BADHANDLE;
}
EXPORT HRESULT WINAPI AVIStreamWriteData(PAVISTREAM stream, DWORD id, LPVOID bytes, LONG size)
{
	return stream ? stream->lpVtbl->WriteData(stream, id, bytes, size) : AVIERR_BADHANDLE;
}
EXPORT HRESULT WINAPI AVIStreamRead(PAVISTREAM stream, LONG start, LONG samples, LPVOID buffer, LONG room, LONG *bytes, LONG *count)
{
	return stream ? stream->lpVtbl->Read(stream, start, samples, buffer, room, bytes, count) : AVIERR_BADHANDLE;
}
EXPORT HRESULT WINAPI AVIStreamWrite(PAVISTREAM stream, LONG start, LONG samples, LPVOID bytes, LONG size, DWORD flags, LONG *written, LONG *written_bytes)
{
	return stream ? stream->lpVtbl->Write(stream, start, samples, bytes, size, flags, written, written_bytes) : AVIERR_BADHANDLE;
}

EXPORT LONG WINAPI AVIStreamStart(PAVISTREAM stream)
{
	AVISTREAMINFOW info;
	return stream && SUCCEEDED(stream->lpVtbl->Info(stream, &info, sizeof info)) ? (LONG)info.dwStart : -1;
}

EXPORT LONG WINAPI AVIStreamLength(PAVISTREAM stream)
{
	AVISTREAMINFOW info;
	return stream && SUCCEEDED(stream->lpVtbl->Info(stream, &info, sizeof info)) ? (LONG)info.dwLength : -1;
}

/* In thousandths of a second. */
EXPORT LONG WINAPI AVIStreamTimeToSample(PAVISTREAM stream, LONG time)
{
	AVISTREAMINFOW info;
	LONGLONG sample;
	if (!stream || time < 0 || FAILED(stream->lpVtbl->Info(stream, &info, sizeof info)) || !info.dwScale || !info.dwRate)
		return -1;
	sample = ((LONGLONG)time * info.dwRate + info.dwScale * 500LL) / (info.dwScale * 1000LL);
	return sample < info.dwStart ? (LONG)info.dwStart : sample >= (LONGLONG)info.dwStart + info.dwLength ? (LONG)(info.dwStart + info.dwLength - 1) : (LONG)sample;
}

EXPORT LONG WINAPI AVIStreamSampleToTime(PAVISTREAM stream, LONG sample)
{
	AVISTREAMINFOW info;
	if (!stream || FAILED(stream->lpVtbl->Info(stream, &info, sizeof info)) || !info.dwScale || !info.dwRate)
		return -1;
	sample = max(sample, (LONG)info.dwStart);
	sample = min(sample, (LONG)(info.dwStart + info.dwLength));
	return (LONG)(((LONGLONG)sample * info.dwScale * 1000 + info.dwRate / 2) / info.dwRate);
}

EXPORT HRESULT WINAPI AVIStreamBeginStreaming(PAVISTREAM stream, LONG start, LONG end, LONG rate)
{
	IAVIStreaming *streaming;
	HRESULT status;
	if (!stream)
		return AVIERR_BADHANDLE;
	if (FAILED(IAVIStream_QueryInterface(stream, &IID_IAVIStreaming, (void **)&streaming)))
		return AVIERR_OK;
	status = streaming->lpVtbl->Begin(streaming, start, end, rate);
	streaming->lpVtbl->Release(streaming);
	return status;
}

EXPORT HRESULT WINAPI AVIStreamEndStreaming(PAVISTREAM stream)
{
	IAVIStreaming *streaming;
	if (stream && SUCCEEDED(IAVIStream_QueryInterface(stream, &IID_IAVIStreaming, (void **)&streaming))) {
		streaming->lpVtbl->End(streaming);
		streaming->lpVtbl->Release(streaming);
	}
	return AVIERR_OK;
}

void *stream_format(IAVIStream *stream, LONG position, LONG *size)
{
	void *format;
	*size = 0;
	if (FAILED(stream->lpVtbl->ReadFormat(stream, position, NULL, size)) || *size <= 0 || !(format = grab(*size)))
		return NULL;
	if (SUCCEEDED(stream->lpVtbl->ReadFormat(stream, position, format, size)))
		return format;
	drop(format);
	return NULL;
}

/* ---- Streams that can be edited ---- */

static IAVIEditStream *editing(IAVIStream *stream)
{
	IAVIEditStream *edit = NULL;
	if (stream)
		IAVIStream_QueryInterface(stream, &IID_IAVIEditStream, (void **)&edit);
	return edit;
}

#define EDIT(call) \
	IAVIEditStream *const edit = editing(stream); \
	HRESULT status; \
	if (!edit) \
		return stream ? AVIERR_UNSUPPORTED : AVIERR_BADHANDLE; \
	status = edit->lpVtbl->call; \
	edit->lpVtbl->Release(edit); \
	return status

EXPORT HRESULT WINAPI EditStreamCut(PAVISTREAM stream, LONG *start, LONG *length, PAVISTREAM *out) { EDIT(Cut(edit, start, length, out)); }
EXPORT HRESULT WINAPI EditStreamCopy(PAVISTREAM stream, LONG *start, LONG *length, PAVISTREAM *out) { EDIT(Copy(edit, start, length, out)); }
EXPORT HRESULT WINAPI EditStreamPaste(PAVISTREAM stream, LONG *position, LONG *length, PAVISTREAM from, LONG start, LONG end)
{
	EDIT(Paste(edit, position, length, from, start, end));
}
EXPORT HRESULT WINAPI EditStreamClone(PAVISTREAM stream, PAVISTREAM *out) { EDIT(Clone(edit, out)); }
EXPORT HRESULT WINAPI EditStreamSetInfoW(PAVISTREAM stream, LPAVISTREAMINFOW info, LONG size) { EDIT(SetInfo(edit, info, size)); }

EXPORT HRESULT WINAPI EditStreamSetInfoA(PAVISTREAM stream, LPAVISTREAMINFOA info, LONG size)
{
	AVISTREAMINFOW wide;
	if (!info || size < (LONG)sizeof *info)
		return AVIERR_BADSIZE;
	widen_info(info, &wide);
	return EditStreamSetInfoW(stream, &wide, sizeof wide);
}

EXPORT HRESULT WINAPI EditStreamSetNameW(PAVISTREAM stream, LPCWSTR name)
{
	AVISTREAMINFOW info;
	HRESULT status;
	if (!name)
		return AVIERR_BADPARAM;
	if (FAILED(status = AVIStreamInfoW(stream, &info, sizeof info)))
		return status;
	lstrcpynW(info.szName, name, ARRAYSIZE(info.szName));
	return EditStreamSetInfoW(stream, &info, sizeof info);
}

EXPORT HRESULT WINAPI EditStreamSetNameA(PAVISTREAM stream, LPCSTR name)
{
	WCHAR wide[64];
	if (!name)
		return AVIERR_BADPARAM;
	wide[63] = 0;
	MultiByteToWideChar(CP_ACP, 0, name, -1, wide, 63);
	return EditStreamSetNameW(stream, wide);
}

/* The names of older programs, which are the ANSI ones. */
#undef AVIFileOpen
#undef AVIFileInfo
#undef AVIFileCreateStream
#undef AVIStreamInfo
#undef AVIStreamOpenFromFile
#undef EditStreamSetInfo
#undef EditStreamSetName
EXPORT HRESULT WINAPI AVIFileOpen(PAVIFILE *out, LPCSTR path, UINT mode, LPCLSID handler) { return AVIFileOpenA(out, path, mode, handler); }
EXPORT HRESULT WINAPI AVIFileInfo(PAVIFILE file, LPAVIFILEINFOA info, LONG size) { return AVIFileInfoA(file, info, size); }
EXPORT HRESULT WINAPI AVIFileCreateStream(PAVIFILE file, PAVISTREAM *out, AVISTREAMINFOA *info) { return AVIFileCreateStreamA(file, out, info); }
EXPORT HRESULT WINAPI AVIStreamInfo(PAVISTREAM stream, LPAVISTREAMINFOA info, LONG size) { return AVIStreamInfoA(stream, info, size); }
EXPORT HRESULT WINAPI AVIStreamOpenFromFile(PAVISTREAM *out, LPCSTR path, DWORD type, LONG number, UINT mode, CLSID *handler)
{
	return AVIStreamOpenFromFileA(out, path, type, number, mode, handler);
}
EXPORT HRESULT WINAPI EditStreamSetInfo(PAVISTREAM stream, LPAVISTREAMINFOA info, LONG size) { return EditStreamSetInfoA(stream, info, size); }
EXPORT HRESULT WINAPI EditStreamSetName(PAVISTREAM stream, LPCSTR name) { return EditStreamSetNameA(stream, name); }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) { return TRUE; }
