/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What programs import from wmvcore.dll. */
#define INITGUID
#include "wmvcore.h"
#include <shlwapi.h>

EXPORT HRESULT WINAPI WMCreateReader(IUnknown *certificate, DWORD rights, IWMReader **out) { return out ? make_reader(out) : E_INVALIDARG; }
EXPORT HRESULT WINAPI WMCreateReaderPriv(IWMReader **out) { return out ? make_reader(out) : E_INVALIDARG; }
EXPORT HRESULT WINAPI WMCreateSyncReader(IUnknown *certificate, DWORD rights, IWMSyncReader **out) { return out ? make_sync_reader(out) : E_INVALIDARG; }
EXPORT HRESULT WINAPI WMCreateSyncReaderPriv(IWMSyncReader **out) { return out ? make_sync_reader(out) : E_INVALIDARG; }
EXPORT HRESULT WINAPI WMCreateProfileManager(IWMProfileManager **out) { return out ? make_profile_manager(out) : E_INVALIDARG; }
EXPORT HRESULT WINAPI WMCreateEditor(IWMMetadataEditor **out) { return out ? make_editor(out) : E_INVALIDARG; }

static HRESULT refused(void **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	return E_NOTIMPL;
}
EXPORT HRESULT WINAPI WMCreateWriter(IUnknown *certificate, IWMWriter **out) { return refused((void **)out); }
EXPORT HRESULT WINAPI WMCreateWriterPriv(IWMWriter **out) { return refused((void **)out); }
EXPORT HRESULT WINAPI WMCreateWriterFileSink(void **out) { return refused(out); }
EXPORT HRESULT WINAPI WMCreateWriterNetworkSink(void **out) { return refused(out); }
EXPORT HRESULT WINAPI WMCreateWriterPushSink(void **out) { return refused(out); }
EXPORT HRESULT WINAPI WMCreateIndexer(void **out) { return refused(out); }
EXPORT HRESULT WINAPI WMCreateBackupRestorer(IUnknown *callback, IWMLicenseBackup **out) { return refused((void **)out); }

/* No file that is protected can be read, so none that can be needs a licence. */
EXPORT HRESULT WINAPI WMIsContentProtected(const WCHAR *name, WINBOOL *out)
{
	source from = {0};
	header about;
	if (!name || !out)
		return E_INVALIDARG;
	*out = FALSE;
	from.file = CreateFileW(name, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	if (from.file == INVALID_HANDLE_VALUE)
		return HRESULT_FROM_WIN32(GetLastError());
	GetFileSizeEx(from.file, (LARGE_INTEGER *)&from.size);
	read_header(&about, &from);
	*out = about.protected_content;
	free_header(&about);
	CloseHandle(from.file);
	return *out ? S_OK : S_FALSE;
}

static BOOL is_one_of(const WCHAR *text, const WCHAR *const *names, int count)
{
	while (count--)
		if (!lstrcmpiW(text, names[count]))
			return TRUE;
	return FALSE;
}
EXPORT HRESULT WINAPI WMCheckURLExtension(const WCHAR *address)
{
	static const WCHAR *const kinds[] = {L".asf", L".wma", L".wmv", L".mp3", L".nsc"};
	return !address ? E_INVALIDARG : is_one_of(PathFindExtensionW(address), kinds, ARRAYSIZE(kinds)) ? S_OK : NS_E_INVALID_NAME;
}
EXPORT HRESULT WINAPI WMCheckURLScheme(const WCHAR *scheme)
{
	static const WCHAR *const schemes[] = {L"mms", L"mmsu", L"mmst", L"rtsp", L"http", L"https", L"file"};
	return scheme && is_one_of(scheme, schemes, ARRAYSIZE(schemes)) ? S_OK : NS_E_INVALID_NAME;
}

/* Whether the bytes are the start of a file that can be read here; without any, how many it takes to tell. */
EXPORT HRESULT WINAPI WMValidateData(BYTE *data, DWORD *size)
{
	static const BYTE asf[] = {0x30, 0x26, 0xb2, 0x75, 0x8e, 0x66, 0xcf, 0x11, 0xa6, 0xd9, 0x00, 0xaa, 0x00, 0x62, 0xce, 0x6c};
	enum { NEEDED = 4096 };
	if (!size)
		return E_INVALIDARG;
	if (!data) {
		*size = NEEDED;
		return S_OK;
	}
	if (*size < sizeof asf) {
		*size = NEEDED;
		return NS_E_SDK_BUFFERTOOSMALL;
	}
	return !memcmp(data, asf, sizeof asf) || !memcmp(data, "ID3", 3) || (data[0] == 0xff && data[1] >= 0xe0) ? S_OK : NS_E_INVALID_DATA;
}
EXPORT HRESULT WINAPI WMIsAvailableOffline(const WCHAR *address, const WCHAR *language, WINBOOL *out)
{
	if (!address || !out)
		return E_INVALIDARG;
	*out = GetFileAttributesW(address) != INVALID_FILE_ATTRIBUTES;
	return S_OK;
}
EXPORT HRESULT WINAPI DllRegisterServer(void) { return S_OK; }

BOOL WINAPI DllMain(HINSTANCE library, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(library);
	return TRUE;
}
