/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The input methods there are for every language, as text services register them, and which one is in use. */
#include "msctf.h"

static const GUID keyboard_category = {0x34745c63, 0xb2f0, 0x4784, {0x8b, 0x67, 0x5e, 0x12, 0xc8, 0x70, 0x1a, 0x31}};
/* What the headers lack. */
#define TF_IPP_FLAG_ACTIVE 1
#define TF_IPP_FLAG_ENABLED 2
#define TF_IPPMF_DONTCARECURRENTINPUTLANGUAGE 4

static const WCHAR user_services[] = L"SOFTWARE\\Microsoft\\CTF\\TIP", assemblies[] = L"SOFTWARE\\Microsoft\\CTF\\Assemblies";

typedef struct {
	ITfInputProcessorProfiles ITfInputProcessorProfiles_iface;
	LONG references;
	ITfInputProcessorProfileMgr ITfInputProcessorProfileMgr_iface;
	ITfSource ITfSource_iface;
	listeners sinks;
} profiles;

static void profiles_free(profiles *self)
{
	drop_listeners(&self->sinks);
	FREE(self);
}

static const interface_place profiles_places[] = {
	{&IID_IUnknown, offsetof(profiles, ITfInputProcessorProfiles_iface)},
	{&IID_ITfInputProcessorProfiles, offsetof(profiles, ITfInputProcessorProfiles_iface)},
	{&IID_ITfInputProcessorProfileMgr, offsetof(profiles, ITfInputProcessorProfileMgr_iface)},
	{&IID_ITfSource, offsetof(profiles, ITfSource_iface)},
};

UNKNOWN(profiles, profiles, ITfInputProcessorProfiles_iface, ITfInputProcessorProfiles)
UNKNOWN(profiles, profiles, ITfInputProcessorProfileMgr_iface, ITfInputProcessorProfileMgr)
UNKNOWN(profiles, profiles, ITfSource_iface, ITfSource)

static LANGID current_language(void) { return LOWORD(GetKeyboardLayout(0)); }

/* "LanguageProfile\0x00000409" and, with a profile, its identifier below. */
static void profile_path(LANGID language, REFGUID profile, WCHAR out[80])
{
	WCHAR name[39] = L"";
	if (profile)
		guid_text(profile, name);
	wsprintfW(out, profile ? L"LanguageProfile\\0x%08x\\%s" : L"LanguageProfile\\0x%08x", language, name);
}

static LSTATUS open_profile(REFCLSID class, LANGID language, REFGUID profile, BOOL create, HKEY *out)
{
	WCHAR path[80];
	profile_path(language, profile, path);
	return open_service(class, path, create, out);
}

/* ---- what is registered ---- */

static HRESULT WINAPI profiles_register(ITfInputProcessorProfiles *iface, REFCLSID class)
{
	HKEY key;
	if (!class)
		return E_INVALIDARG;
	if (open_service(class, NULL, TRUE, &key) != ERROR_SUCCESS)
		return E_FAIL;
	RegCloseKey(key);
	return S_OK;
}

static HRESULT WINAPI profiles_unregister(ITfInputProcessorProfiles *iface, REFCLSID class)
{
	WCHAR name[39];
	HKEY key;
	if (!class)
		return E_INVALIDARG;
	if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, user_services, 0, KEY_READ | KEY_WRITE, &key) != ERROR_SUCCESS)
		return E_FAIL;
	guid_text(class, name);
	const LSTATUS status = RegDeleteTreeW(key, name);
	RegCloseKey(key);
	return status == ERROR_SUCCESS ? S_OK : E_FAIL;
}

static void set_text(HKEY key, const WCHAR *name, const WCHAR *text, ULONG length)
{
	WCHAR *const copy = text ? ALLOC((length + 1) * sizeof *copy) : NULL;
	if (!copy)
		return;
	CopyMemory(copy, text, length * sizeof *copy);
	RegSetValueExW(key, name, 0, REG_SZ, (const BYTE *)copy, (length + 1) * sizeof *copy);
	FREE(copy);
}
