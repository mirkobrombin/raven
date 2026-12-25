/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* fltlib.dll: the filters between programs and the file system. They are kernel drivers, which are not loaded here, so there is no filter, no
   instance and no port to talk to one; the names of the volumes are the system's. */
#include <windows.h>

#define EXPORT __declspec(dllexport)
#define NO_FILTER ((HRESULT)0x801F0013)
#define NO_MORE HRESULT_FROM_WIN32(ERROR_NO_MORE_ITEMS)
#define MISSING HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)

EXPORT HRESULT WINAPI FilterGetDosName(LPCWSTR volume, LPWSTR name, DWORD room)
{
	WCHAR drive[] = L"A:", target[MAX_PATH];
	if (!volume || !name)
		return E_INVALIDARG;
	for (; drive[0] <= L'Z'; ++drive[0]) {
		if (!QueryDosDeviceW(drive, target, MAX_PATH) || lstrcmpiW(target, volume))
			continue;
		if (room < 3)
			return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
		lstrcpyW(name, drive);
		return S_OK;
	}
	return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
}

EXPORT HRESULT WINAPI FilterLoad(LPCWSTR filter) { return filter ? MISSING : E_INVALIDARG; }
EXPORT HRESULT WINAPI FilterUnload(LPCWSTR filter) { return filter ? NO_FILTER : E_INVALIDARG; }
EXPORT HRESULT WINAPI FilterCreate(LPCWSTR filter, HANDLE *out)
{
	if (!filter || !out)
		return E_INVALIDARG;
	*out = NULL;
	return NO_FILTER;
}
EXPORT HRESULT WINAPI FilterInstanceCreate(LPCWSTR filter, LPCWSTR volume, LPCWSTR instance, HANDLE *out) { return FilterCreate(filter, out); }
EXPORT HRESULT WINAPI FilterAttach(LPCWSTR filter, LPCWSTR volume, LPCWSTR instance, DWORD room, LPWSTR name) { return filter && volume ? NO_FILTER : E_INVALIDARG; }
EXPORT HRESULT WINAPI FilterAttachAtAltitude(LPCWSTR filter, LPCWSTR volume, LPCWSTR altitude, LPCWSTR instance, DWORD room, LPWSTR name)
{
	return filter && volume && altitude ? NO_FILTER : E_INVALIDARG;
}
EXPORT HRESULT WINAPI FilterDetach(LPCWSTR filter, LPCWSTR volume, LPCWSTR instance) { return filter && volume ? NO_FILTER : E_INVALIDARG; }
EXPORT HRESULT WINAPI FilterConnectCommunicationPort(LPCWSTR port, DWORD options, LPCVOID context, WORD size, LPSECURITY_ATTRIBUTES security, HANDLE *out)
{
	if (!port || !out)
		return E_INVALIDARG;
	*out = INVALID_HANDLE_VALUE;
	return MISSING;
}
EXPORT HRESULT WINAPI FilterSendMessage(HANDLE port, LPVOID in, DWORD in_size, LPVOID out, DWORD out_size, LPDWORD returned) { return E_HANDLE; }
EXPORT HRESULT WINAPI FilterGetMessage(HANDLE port, void *message, DWORD size, LPOVERLAPPED overlapped) { return E_HANDLE; }
EXPORT HRESULT WINAPI FilterReplyMessage(HANDLE port, void *reply, DWORD size) { return E_HANDLE; }

static HRESULT nothing(LPDWORD returned, HANDLE *out)
{
	if (!returned || !out)
		return E_INVALIDARG;
	*returned = 0;
	*out = INVALID_HANDLE_VALUE;
	return NO_MORE;
}

EXPORT HRESULT WINAPI FilterFindFirst(int kind, LPVOID buffer, DWORD size, LPDWORD returned, LPHANDLE out) { return nothing(returned, out); }
EXPORT HRESULT WINAPI FilterInstanceFindFirst(LPCWSTR filter, int kind, LPVOID buffer, DWORD size, LPDWORD returned, LPHANDLE out)
{
	return filter ? nothing(returned, out) : E_INVALIDARG;
}
EXPORT HRESULT WINAPI FilterVolumeFindFirst(int kind, LPVOID buffer, DWORD size, LPDWORD returned, LPHANDLE out) { return nothing(returned, out); }
EXPORT HRESULT WINAPI FilterVolumeInstanceFindFirst(LPCWSTR volume, int kind, LPVOID buffer, DWORD size, LPDWORD returned, LPHANDLE out)
{
	return volume ? nothing(returned, out) : E_INVALIDARG;
}
#define NEXT(name) EXPORT HRESULT WINAPI name(HANDLE find, int kind, LPVOID buffer, DWORD size, LPDWORD returned) { return E_HANDLE; }
NEXT(FilterFindNext)
NEXT(FilterInstanceFindNext)
NEXT(FilterVolumeFindNext)
NEXT(FilterVolumeInstanceFindNext)
NEXT(FilterGetInformation)
NEXT(FilterInstanceGetInformation)
#define CLOSE(name) EXPORT HRESULT WINAPI name(HANDLE handle) { return handle && handle != INVALID_HANDLE_VALUE ? E_HANDLE : S_OK; }
CLOSE(FilterClose)
CLOSE(FilterFindClose)
CLOSE(FilterInstanceClose)
CLOSE(FilterInstanceFindClose)
CLOSE(FilterVolumeFindClose)
CLOSE(FilterVolumeInstanceFindClose)

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) { return TRUE; }
