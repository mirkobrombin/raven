/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mf component: what works on any object of Media Foundation. */
#include "mf.h"

EXPORT HRESULT WINAPI MFGetService(IUnknown *object, REFGUID service, REFIID iid, LPVOID *out)
{
	IMFGetService *services;
	HRESULT status;
	if (!object || !out)
		return E_POINTER;
	*out = NULL;
	if (FAILED(status = IUnknown_QueryInterface(object, &IID_IMFGetService, (void **)&services)))
		return status;
	status = IMFGetService_GetService(services, service, iid, out);
	IMFGetService_Release(services);
	return status;
}

EXPORT HRESULT WINAPI MFShutdownObject(IUnknown *object)
{
	IMFShutdown *shutdown;
	if (object && SUCCEEDED(IUnknown_QueryInterface(object, &IID_IMFShutdown, (void **)&shutdown))) {
		IMFShutdown_Shutdown(shutdown);
		IMFShutdown_Release(shutdown);
	}
	return S_OK;
}

/* A vector of strings the caller frees with PropVariantClear. */
static HRESULT give_strings(const WCHAR *const *strings, ULONG count, PROPVARIANT *out)
{
	ULONG index;
	if (!out)
		return E_POINTER;
	PropVariantInit(out);
	if (!(out->calpwstr.pElems = CoTaskMemAlloc(count * sizeof *strings)))
		return E_OUTOFMEMORY;
	out->vt = VT_VECTOR | VT_LPWSTR;
	for (index = 0; index < count; ++index) {
		const SIZE_T size = (lstrlenW(strings[index]) + 1) * sizeof(WCHAR);
		if (!(out->calpwstr.pElems[index] = CoTaskMemAlloc(size))) {
			PropVariantClear(out);
			return E_OUTOFMEMORY;
		}
		memcpy(out->calpwstr.pElems[index], strings[index], size);
		out->calpwstr.cElems = index + 1;
	}
	return S_OK;
}

EXPORT HRESULT WINAPI MFGetSupportedSchemes(PROPVARIANT *out)
{
	static const WCHAR *const schemes[] = {L"file:"};
	return give_strings(schemes, ARRAYSIZE(schemes), out);
}

EXPORT HRESULT WINAPI MFGetSupportedMimeTypes(PROPVARIANT *out)
{
	static const WCHAR *const types[] = {L"video/mp4", L"video/quicktime", L"video/x-m4v", L"video/3gpp", L"video/x-msvideo", L"video/avi",
		L"video/x-ms-wmv", L"video/x-ms-asf", L"video/webm", L"video/x-matroska", L"video/ogg", L"audio/mp4", L"audio/x-m4a", L"audio/aac",
		L"audio/mpeg", L"audio/mp3", L"audio/wav", L"audio/x-wav", L"audio/flac", L"audio/ogg", L"audio/x-ms-wma"};
	return give_strings(types, ARRAYSIZE(types), out);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		start_topologies();
	else if (reason == DLL_PROCESS_DETACH && !reserved)
		end_topologies();
	return TRUE;
}

/* S_OK when the content of a stream is protected and wants a protected session to play in, S_FALSE when any session does. */
EXPORT HRESULT WINAPI MFRequireProtectedEnvironment(IMFPresentationDescriptor *presentation)
{
	DWORD count = 0, index;
	HRESULT status;
	if (!presentation)
		return E_POINTER;
	if (FAILED(status = IMFPresentationDescriptor_GetStreamDescriptorCount(presentation, &count)))
		return status;
	for (index = 0; index < count; ++index) {
		IMFStreamDescriptor *stream;
		BOOL selected;
		UINT32 guarded = 0;
		if (FAILED(status = IMFPresentationDescriptor_GetStreamDescriptorByIndex(presentation, index, &selected, &stream)))
			return status;
		IMFStreamDescriptor_GetUINT32(stream, &MF_SD_PROTECTED, &guarded);
		IMFStreamDescriptor_Release(stream);
		if (guarded)
			return S_OK;
	}
	return S_FALSE;
}
