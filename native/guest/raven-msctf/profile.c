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

static HRESULT WINAPI profiles_add_language(ITfInputProcessorProfiles *iface, REFCLSID class, LANGID language, REFGUID profile, const WCHAR *description,
	ULONG description_length, const WCHAR *icon, ULONG icon_length, ULONG icon_index)
{
	HKEY key;
	if (!class || !profile || !description)
		return E_INVALIDARG;
	if (open_profile(class, language, profile, TRUE, &key) != ERROR_SUCCESS)
		return E_FAIL;
	set_text(key, L"Description", description, description_length);
	if (icon) {
		set_text(key, L"IconFile", icon, icon_length);
		RegSetValueExW(key, L"IconIndex", 0, REG_DWORD, (const BYTE *)&icon_index, sizeof icon_index);
	}
	RegCloseKey(key);
	return S_OK;
}

static HRESULT WINAPI profiles_remove_language(ITfInputProcessorProfiles *iface, REFCLSID class, LANGID language, REFGUID profile)
{
	WCHAR path[80];
	HKEY key;
	if (!class || !profile)
		return E_INVALIDARG;
	profile_path(language, profile, path);
	if (open_service(class, NULL, TRUE, &key) != ERROR_SUCCESS)
		return E_FAIL;
	const LSTATUS status = RegDeleteTreeW(key, path);
	RegCloseKey(key);
	return status == ERROR_SUCCESS ? S_OK : E_FAIL;
}

static HRESULT WINAPI profiles_services(ITfInputProcessorProfiles *iface, IEnumGUID **out)
{
	GUID *all = NULL, class;
	ULONG count = 0, room = 0;
	HKEY key;
	if (!out)
		return E_INVALIDARG;
	if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, user_services, 0, KEY_READ, &key) == ERROR_SUCCESS) {
		for (DWORD at = 0; next_guid(key, &at, &class);) {
			GUID *const place = grow((void **)&all, &count, &room, sizeof *all);
			if (place)
				*place = class;
		}
		RegCloseKey(key);
	}
	const HRESULT result = create_list(LIST_GUIDS, all, count, (void **)out);
	FREE(all);
	return result;
}

/* Whether the user wants the profile: the user's choice stands before the one the service was registered with. */
static BOOL enabled(REFCLSID class, LANGID language, REFGUID profile)
{
	WCHAR below[80], name[39], path[200];
	DWORD value = TRUE, size = sizeof value;
	HKEY key;
	profile_path(language, profile, below);
	guid_text(class, name);
	wsprintfW(path, L"%s\\%s\\%s", user_services, name, below);
	if (RegGetValueW(HKEY_CURRENT_USER, path, L"Enable", RRF_RT_REG_DWORD, NULL, &value, &size) == ERROR_SUCCESS)
		return value != 0;
	if (open_service(class, below, FALSE, &key) != ERROR_SUCCESS)
		return FALSE;
	size = sizeof value;
	if (RegGetValueW(key, NULL, L"Enable", RRF_RT_REG_DWORD, NULL, &value, &size) != ERROR_SUCCESS)
		value = TRUE;
	RegCloseKey(key);
	return value != 0;
}

static HRESULT WINAPI profiles_enable(ITfInputProcessorProfiles *iface, REFCLSID class, LANGID language, REFGUID profile, BOOL enable)
{
	WCHAR below[80], name[39], path[200];
	const DWORD value = enable != 0;
	if (!class || !profile)
		return E_INVALIDARG;
	profile_path(language, profile, below);
	guid_text(class, name);
	wsprintfW(path, L"%s\\%s\\%s", user_services, name, below);
	return RegSetKeyValueW(HKEY_CURRENT_USER, path, L"Enable", REG_DWORD, &value, sizeof value) == ERROR_SUCCESS ? S_OK : E_FAIL;
}

static HRESULT WINAPI profiles_enabled(ITfInputProcessorProfiles *iface, REFCLSID class, LANGID language, REFGUID profile, BOOL *out)
{
	if (!class || !profile || !out)
		return E_INVALIDARG;
	*out = enabled(class, language, profile);
	return S_OK;
}

static HRESULT WINAPI profiles_enable_default(ITfInputProcessorProfiles *iface, REFCLSID class, LANGID language, REFGUID profile, BOOL enable)
{
	const DWORD value = enable != 0;
	HKEY key;
	if (!class || !profile)
		return E_INVALIDARG;
	if (open_profile(class, language, profile, TRUE, &key) != ERROR_SUCCESS)
		return E_FAIL;
	const LSTATUS status = RegSetValueExW(key, L"Enable", 0, REG_DWORD, (const BYTE *)&value, sizeof value);
	RegCloseKey(key);
	return status == ERROR_SUCCESS ? S_OK : E_FAIL;
}

static HRESULT WINAPI profiles_substitute(ITfInputProcessorProfiles *iface, REFCLSID class, LANGID language, REFGUID profile, HKL layout)
{
	WCHAR text[16];
	HKEY key;
	if (!class || !profile)
		return E_INVALIDARG;
	if (open_profile(class, language, profile, TRUE, &key) != ERROR_SUCCESS)
		return E_FAIL;
	const int length = wsprintfW(text, L"0x%08x", (DWORD)(ULONG_PTR)layout);
	set_text(key, L"SubstituteLayout", text, length);
	RegCloseKey(key);
	return S_OK;
}

static HRESULT WINAPI profiles_description(ITfInputProcessorProfiles *iface, REFCLSID class, LANGID language, REFGUID profile, BSTR *out)
{
	WCHAR text[256];
	DWORD size = sizeof text;
	HKEY key;
	if (!class || !profile || !out)
		return E_INVALIDARG;
	*out = NULL;
	if (open_profile(class, language, profile, FALSE, &key) != ERROR_SUCCESS)
		return E_FAIL;
	const LSTATUS status = RegGetValueW(key, NULL, L"Description", RRF_RT_REG_SZ, NULL, text, &size);
	RegCloseKey(key);
	if (status == ERROR_SUCCESS)
		*out = SysAllocString(text);
	return *out ? S_OK : E_FAIL;
}

/* ---- which one is in use ---- */

/* The profile in use for each language; an identifier of zeros is the keyboard itself. */
typedef struct {
	LANGID language;
	CLSID class;
	GUID profile;
	ITfTextInputProcessor *service;
} active_profile;

static DWORD slot = TLS_OUT_OF_INDEXES;

/* What this thread has in use. */
static active_profile *active(void)
{
	static LONG made;
	if (slot == TLS_OUT_OF_INDEXES && !InterlockedExchange(&made, TRUE))
		slot = TlsAlloc();
	active_profile *one = TlsGetValue(slot);
	if (!one && (one = ALLOC(sizeof *one)))
		TlsSetValue(slot, one);
	return one;
}

static void stop_service(active_profile *one)
{
	if (!one->service)
		return;
	ITfTextInputProcessor *const service = one->service;
	one->service = NULL;
	CALL(service, Deactivate);
	CALL(service, Release);
}

/* A text service starts to work on this thread. */
static HRESULT start_service(active_profile *one, REFCLSID class)
{
	manager *const own = current_manager();
	TfClientId client;
	ITfTextInputProcessor *service;
	if (!own)
		return S_OK;
	HRESULT result = CoCreateInstance(class, NULL, CLSCTX_INPROC_SERVER, &IID_ITfTextInputProcessor, (void **)&service);
	if (FAILED(result))
		return result;
	result = manager_client(own, class, &client);
	if (SUCCEEDED(result))
		result = CALL(service, Activate, (ITfThreadMgr *)manager_interface(own), client);
	if (FAILED(result)) {
		CALL(service, Release);
		return result;
	}
	one->service = service;
	return S_OK;
}

static HKL layout_of(LANGID language)
{
	HKL all[64];
	const int count = GetKeyboardLayoutList(COUNT(all), all);
	for (int index = 0; index < count; ++index)
		if (LOWORD(all[index]) == language)
			return all[index];
	return NULL;
}

static HRESULT WINAPI profiles_language(ITfInputProcessorProfiles *iface, LANGID *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = current_language();
	return S_OK;
}

static HRESULT WINAPI profiles_change_language(ITfInputProcessorProfiles *iface, LANGID language)
{
	profiles *const self = OWNER(profiles, ITfInputProcessorProfiles_iface, iface);
	const HKL layout = layout_of(language);
	BOOL accepted = TRUE;
	if (!layout)
		return E_FAIL;
	if (language == current_language())
		return S_OK;
	FOR_LISTENERS(ITfLanguageProfileNotifySink, asked, &self->sinks, &IID_ITfLanguageProfileNotifySink) {
		BOOL fine = TRUE;
		if (SUCCEEDED(CALL(asked, OnLanguageChange, language, &fine)) && !fine)
			accepted = FALSE;
	}
	if (!accepted || !ActivateKeyboardLayout(layout, 0))
		return E_FAIL;
	FOR_LISTENERS(ITfLanguageProfileNotifySink, told, &self->sinks, &IID_ITfLanguageProfileNotifySink)
		CALL(told, OnLanguageChanged);
	return S_OK;
}

static HRESULT WINAPI profiles_languages(ITfInputProcessorProfiles *iface, LANGID **out, ULONG *count)
{
	HKL all[64];
	if (!out || !count)
		return E_INVALIDARG;
	*count = 0;
	*out = CoTaskMemAlloc(COUNT(all) * sizeof **out);
	if (!*out)
		return E_OUTOFMEMORY;
	const int layouts = GetKeyboardLayoutList(COUNT(all), all);
	for (int index = 0; index < layouts; ++index) {
		ULONG at = 0;
		while (at < *count && (*out)[at] != LOWORD(all[index]))
			++at;
		if (at == *count)
			(*out)[(*count)++] = LOWORD(all[index]);
	}
	return S_OK;
}

static void default_path(LANGID language, REFGUID category, WCHAR out[128])
{
	WCHAR name[39];
	guid_text(category, name);
	wsprintfW(out, L"%s\\0x%08x\\%s", assemblies, language, name);
}

static BOOL read_guid(HKEY root, const WCHAR *path, const WCHAR *value, GUID *out)
{
	WCHAR text[40];
	DWORD size = sizeof text;
	return RegGetValueW(root, path, value, RRF_RT_REG_SZ, NULL, text, &size) == ERROR_SUCCESS && CLSIDFromString(text, out) == S_OK;
}

static BOOL keyboard_for(LANGID language)
{
	HKL all[32];
	for (int left = GetKeyboardLayoutList(COUNT(all), all); left-- > 0;)
		if (LOWORD(all[left]) == language)
			return TRUE;
	return FALSE;
}

static HRESULT WINAPI profiles_default(ITfInputProcessorProfiles *iface, LANGID language, REFGUID category, CLSID *class, GUID *profile)
{
	WCHAR path[128];
	if (!category || !class || !profile)
		return E_INVALIDARG;
	*class = *profile = (GUID){0};
	default_path(language, category, path);
	if (read_guid(HKEY_CURRENT_USER, path, L"Default", class) && read_guid(HKEY_CURRENT_USER, path, L"Profile", profile))
		return S_OK;
	*class = *profile = (GUID){0};
	/* Windows keeps an empty entry for each language the user has a keyboard for. */
	return keyboard_for(language) ? S_OK : S_FALSE;
}

/* The category a service belongs to, which is the keyboard unless it says otherwise. */
static GUID category_of(REFCLSID class)
{
	static const GUID others[] = {
		{0xb5a73cd1, 0x8355, 0x426b, {0xa1, 0x61, 0x25, 0x98, 0x08, 0xf2, 0x6b, 0x14}},         /* speech */
		{0x246ecb87, 0xc2f2, 0x4abe, {0x90, 0x5b, 0xc8, 0xb3, 0x8a, 0xdd, 0x2c, 0x43}},         /* handwriting */
	};
	for (UINT index = 0; index < COUNT(others); ++index) {
		WCHAR name[39], own[39], path[128];
		HKEY key;
		guid_text(&others[index], name);
		guid_text(class, own);
		wsprintfW(path, L"Category\\Category\\%s\\%s", name, own);
		if (open_service(class, path, FALSE, &key) == ERROR_SUCCESS) {
			RegCloseKey(key);
			return others[index];
		}
	}
	return keyboard_category;
}

static HRESULT WINAPI profiles_set_default(ITfInputProcessorProfiles *iface, LANGID language, REFCLSID class, REFGUID profile)
{
	WCHAR path[128], text[39];
	if (!class || !profile)
		return E_INVALIDARG;
	const GUID category = category_of(class);
	default_path(language, &category, path);
	guid_text(class, text);
	if (RegSetKeyValueW(HKEY_CURRENT_USER, path, L"Default", REG_SZ, text, sizeof text) != ERROR_SUCCESS)
		return E_FAIL;
	guid_text(profile, text);
	return RegSetKeyValueW(HKEY_CURRENT_USER, path, L"Profile", REG_SZ, text, sizeof text) == ERROR_SUCCESS ? S_OK : E_FAIL;
}

static void tell_list(const listeners *all, const active_profile *which, BOOL activated)
{
	FOR_LISTENERS(ITfActiveLanguageProfileNotifySink, older, all, &IID_ITfActiveLanguageProfileNotifySink)
		CALL(older, OnActivated, &which->class, &which->profile, activated);
	FOR_LISTENERS(ITfInputProcessorProfileActivationSink, newer, all, &IID_ITfInputProcessorProfileActivationSink)
		CALL(newer, OnActivated, TF_PROFILETYPE_INPUTPROCESSOR, which->language, &which->class, &keyboard_category, &which->profile, NULL,
			activated ? TF_IPSINK_FLAG_ACTIVE : 0);
}

/* Those who listen to the profiles hear of it, and those who listen to the thread. */
static void tell_active(profiles *self, manager *thread, const active_profile *which, BOOL activated)
{
	const active_profile copy = *which;
	tell_list(&self->sinks, &copy, activated);
	if (thread)
		tell_list(manager_sinks(thread), &copy, activated);
}

static HRESULT activate(profiles *self, REFCLSID class, LANGID language, REFGUID profile)
{
	active_profile *const now = active();
	if (!now)
		return E_OUTOFMEMORY;
	const active_profile before = *now;
	const BOOL changes = !IsEqualGUID(&before.class, class);
	HRESULT result = S_OK;
	if (changes) {
		stop_service(now);
		if (!IsEqualGUID(class, &(GUID){0}))
			result = start_service(now, class);
	}
	if (FAILED(result)) {
		now->class = now->profile = (GUID){0};
		return result;
	}
	now->language = language;
	now->class = *class;
	now->profile = *profile;
	if (changes || !IsEqualGUID(&before.profile, profile)) {
		manager *const thread = current_manager();
		if (!IsEqualGUID(&before.class, &(GUID){0}))
			tell_active(self, thread, &before, FALSE);
		if (!IsEqualGUID(class, &(GUID){0}))
			tell_active(self, thread, now, TRUE);
	}
	return S_OK;
}

static HRESULT WINAPI profiles_activate_language(ITfInputProcessorProfiles *iface, REFCLSID class, LANGID language, REFGUID profile)
{
	if (!class || !profile)
		return E_INVALIDARG;
	if (language != current_language() || !enabled(class, language, profile))
		return E_FAIL;
	return activate(OWNER(profiles, ITfInputProcessorProfiles_iface, iface), class, language, profile);
}

static HRESULT WINAPI profiles_active(ITfInputProcessorProfiles *iface, REFCLSID class, LANGID *language, GUID *profile)
{
	const active_profile *const now = active();
	if (!class || !language || !profile)
		return E_INVALIDARG;
	const BOOL used = now && !IsEqualGUID(class, &(GUID){0}) && IsEqualGUID(&now->class, class);
	*language = used ? now->language : current_language();
	*profile = used ? now->profile : (GUID){0};
	return used ? S_OK : S_FALSE;
}

static BOOL is_active(REFCLSID class, LANGID language, REFGUID profile)
{
	const active_profile *const now = active();
	return now && now->language == language && IsEqualGUID(&now->class, class) && IsEqualGUID(&now->profile, profile);
}

/* Goes through every profile of a language, or of all of them for zero. */
static ULONG collect(LANGID language, TF_LANGUAGEPROFILE **out)
{
	ULONG count = 0, room = 0;
	CLSID class;
	HKEY services, languages, key;
	*out = NULL;
	if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, user_services, 0, KEY_READ, &services) != ERROR_SUCCESS)
		return 0;
	for (DWORD at = 0; next_guid(services, &at, &class);) {
		WCHAR name[32];
		DWORD length = COUNT(name);
		if (open_service(&class, L"LanguageProfile", FALSE, &languages) != ERROR_SUCCESS)
			continue;
		for (DWORD index = 0; RegEnumKeyExW(languages, index, name, &length, NULL, NULL, NULL, NULL) == ERROR_SUCCESS; ++index, length = COUNT(name)) {
			DWORD found = 0;
			GUID profile;
			for (const WCHAR *digit = name + (length > 2 ? 2 : 0); *digit; ++digit)
				found = found * 16 + (*digit <= '9' ? *digit - '0' : (*digit | 32) - 'a' + 10);
			if ((language && found != language) || RegOpenKeyExW(languages, name, 0, KEY_READ, &key) != ERROR_SUCCESS)
				continue;
			for (DWORD place = 0; next_guid(key, &place, &profile);) {
				TF_LANGUAGEPROFILE *const added = grow((void **)out, &count, &room, sizeof **out);
				if (added)
					*added = (TF_LANGUAGEPROFILE){class, (LANGID)found, category_of(&class), is_active(&class, (LANGID)found, &profile), profile};
			}
			RegCloseKey(key);
		}
		RegCloseKey(languages);
	}
	RegCloseKey(services);
	return count;
}

static HRESULT WINAPI profiles_of_language(ITfInputProcessorProfiles *iface, LANGID language, IEnumTfLanguageProfiles **out)
{
	TF_LANGUAGEPROFILE *all;
	if (!out)
		return E_INVALIDARG;
	const ULONG count = collect(language, &all);
	const HRESULT result = create_list(LIST_LANGUAGES, all, count, (void **)out);
	FREE(all);
	return result;
}

/* ---- the newer interface, for which keyboards are profiles too ---- */

static TF_INPUTPROCESSORPROFILE of_layout(HKL layout)
{
	const active_profile *const now = active();
	const BOOL used = layout == GetKeyboardLayout(0) && (!now || !now->service);
	return (TF_INPUTPROCESSORPROFILE){.dwProfileType = TF_PROFILETYPE_KEYBOARDLAYOUT, .langid = LOWORD(layout), .catid = keyboard_category, .hkl = layout,
		.dwFlags = TF_IPP_FLAG_ENABLED | (used ? TF_IPP_FLAG_ACTIVE : 0)};
}

static TF_INPUTPROCESSORPROFILE of_service(const TF_LANGUAGEPROFILE *from)
{
	return (TF_INPUTPROCESSORPROFILE){.dwProfileType = TF_PROFILETYPE_INPUTPROCESSOR, .langid = from->langid, .clsid = from->clsid,
		.guidProfile = from->guidProfile, .catid = from->catid, .dwFlags = (from->fActive ? TF_IPP_FLAG_ACTIVE : 0) |
			(enabled(&from->clsid, from->langid, &from->guidProfile) ? TF_IPP_FLAG_ENABLED : 0)};
}

static HRESULT WINAPI mgr_activate(ITfInputProcessorProfileMgr *iface, DWORD type, LANGID language, REFCLSID class, REFGUID profile, HKL layout, DWORD flags)
{
	profiles *const self = OWNER(profiles, ITfInputProcessorProfileMgr_iface, iface);
	const GUID none = {0};
	if (type == TF_PROFILETYPE_KEYBOARDLAYOUT) {
		if (!layout || !ActivateKeyboardLayout(layout, 0))
			return E_INVALIDARG;
		return activate(self, &none, language, &none);
	}
	if (type != TF_PROFILETYPE_INPUTPROCESSOR || !class || !profile || layout)
		return E_INVALIDARG;
	if (!enabled(class, language, profile))
		return E_FAIL;
	if (language != current_language())
		return (flags & TF_IPPMF_DONTCARECURRENTINPUTLANGUAGE) ? S_FALSE : E_INVALIDARG;
	return activate(self, class, language, profile);
}

static HRESULT WINAPI mgr_deactivate(ITfInputProcessorProfileMgr *iface, DWORD type, LANGID language, REFCLSID class, REFGUID profile, HKL layout, DWORD flags)
{
	const GUID none = {0};
	if (type != TF_PROFILETYPE_INPUTPROCESSOR || !class || !profile)
		return E_INVALIDARG;
	return is_active(class, language, profile) ? activate(OWNER(profiles, ITfInputProcessorProfileMgr_iface, iface), &none, language, &none) : S_OK;
}

static HRESULT WINAPI mgr_get(ITfInputProcessorProfileMgr *iface, DWORD type, LANGID language, REFCLSID class, REFGUID profile, HKL layout, TF_INPUTPROCESSORPROFILE *out)
{
	HKEY key;
	if (!out)
		return E_INVALIDARG;
	if (type == TF_PROFILETYPE_KEYBOARDLAYOUT) {
		*out = of_layout(layout);
		return S_OK;
	}
	if (type != TF_PROFILETYPE_INPUTPROCESSOR || !class || !profile)
		return E_INVALIDARG;
	if (open_profile(class, language, profile, FALSE, &key) != ERROR_SUCCESS)
		return E_FAIL;
	RegCloseKey(key);
	*out = of_service(&(TF_LANGUAGEPROFILE){*class, language, category_of(class), is_active(class, language, profile), *profile});
	return S_OK;
}

static HRESULT WINAPI mgr_list(ITfInputProcessorProfileMgr *iface, LANGID language, IEnumTfInputProcessorProfiles **out)
{
	HKL layouts[64];
	TF_LANGUAGEPROFILE *services;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	const int layout_count = GetKeyboardLayoutList(COUNT(layouts), layouts);
	const ULONG service_count = collect(language, &services);
	TF_INPUTPROCESSORPROFILE *const all = ALLOC((layout_count + service_count + 1) * sizeof *all);
	ULONG count = 0;
	for (int index = 0; all && index < layout_count; ++index)
		if (!language || LOWORD(layouts[index]) == language)
			all[count++] = of_layout(layouts[index]);
	for (ULONG index = 0; all && index < service_count; ++index)
		all[count++] = of_service(&services[index]);
	const HRESULT result = all ? create_list(LIST_PROFILES, all, count, (void **)out) : E_OUTOFMEMORY;
	FREE(services);
	FREE(all);
	return result;
}

static HRESULT WINAPI mgr_release_service(ITfInputProcessorProfileMgr *iface, REFCLSID class, DWORD flags)
{
	active_profile *const now = active();
	if (!class)
		return E_INVALIDARG;
	if (now && IsEqualGUID(&now->class, class))
		stop_service(now);
	return S_OK;
}

static HRESULT WINAPI mgr_register(ITfInputProcessorProfileMgr *iface, REFCLSID class, LANGID language, REFGUID profile, const WCHAR *description, ULONG description_length,
	const WCHAR *icon, ULONG icon_length, ULONG icon_index, HKL substitute, DWORD preferred, BOOL enable, DWORD flags)
{
	ITfInputProcessorProfiles *const older = &OWNER(profiles, ITfInputProcessorProfileMgr_iface, iface)->ITfInputProcessorProfiles_iface;
	HRESULT result = profiles_add_language(older, class, language, profile, description, description_length, icon, icon_length, icon_index);
	if (SUCCEEDED(result) && substitute)
		result = profiles_substitute(older, class, language, profile, substitute);
	return SUCCEEDED(result) ? profiles_enable_default(older, class, language, profile, enable) : result;
}

static HRESULT WINAPI mgr_unregister(ITfInputProcessorProfileMgr *iface, REFCLSID class, LANGID language, REFGUID profile, DWORD flags)
{
	return profiles_remove_language(&OWNER(profiles, ITfInputProcessorProfileMgr_iface, iface)->ITfInputProcessorProfiles_iface, class, language, profile);
}

static HRESULT WINAPI mgr_active(ITfInputProcessorProfileMgr *iface, REFGUID category, TF_INPUTPROCESSORPROFILE *out)
{
	const active_profile *const now = active();
	if (!category || !out)
		return E_INVALIDARG;
	*out = (TF_INPUTPROCESSORPROFILE){0};
	if (!IsEqualGUID(category, &keyboard_category))
		return S_FALSE;
	*out = now && now->service ? of_service(&(TF_LANGUAGEPROFILE){now->class, now->language, keyboard_category, TRUE, now->profile}) :
		of_layout(GetKeyboardLayout(0));
	return S_OK;
}

static HRESULT WINAPI profiles_listen(ITfSource *iface, REFIID iid, IUnknown *sink, DWORD *cookie)
{
	static const IID *const known[] = {&IID_ITfLanguageProfileNotifySink, &IID_ITfActiveLanguageProfileNotifySink, &IID_ITfInputProcessorProfileActivationSink};
	return add_listener(&OWNER(profiles, ITfSource_iface, iface)->sinks, known, COUNT(known), iid, sink, cookie);
}

static HRESULT WINAPI profiles_deafen(ITfSource *iface, DWORD cookie)
{
	return drop_listener(&OWNER(profiles, ITfSource_iface, iface)->sinks, cookie);
}

HRESULT create_profiles(IUnknown *outer, REFIID riid, void **out)
{
	static ITfInputProcessorProfilesVtbl methods = {profiles_ITfInputProcessorProfiles_iface_query, profiles_ITfInputProcessorProfiles_iface_add,
		profiles_ITfInputProcessorProfiles_iface_release, profiles_register, profiles_unregister, profiles_add_language, profiles_remove_language,
		profiles_services, profiles_default, profiles_set_default, profiles_activate_language, profiles_active, profiles_description, profiles_language,
		profiles_change_language, profiles_languages, profiles_of_language, profiles_enable, profiles_enabled, profiles_enable_default, profiles_substitute};
	static ITfInputProcessorProfileMgrVtbl newer = {profiles_ITfInputProcessorProfileMgr_iface_query, profiles_ITfInputProcessorProfileMgr_iface_add,
		profiles_ITfInputProcessorProfileMgr_iface_release, mgr_activate, mgr_deactivate, mgr_get, mgr_list, mgr_release_service, mgr_register,
		mgr_unregister, mgr_active};
	static ITfSourceVtbl source = {profiles_ITfSource_iface_query, profiles_ITfSource_iface_add, profiles_ITfSource_iface_release, profiles_listen,
		profiles_deafen};
	*out = NULL;
	if (outer)
		return CLASS_E_NOAGGREGATION;
	profiles *const self = ALLOC(sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	*self = (profiles){{&methods}, 1, {&newer}, {&source}};
	InterlockedIncrement(&objects);
	const HRESULT result = CALL(&self->ITfInputProcessorProfiles_iface, QueryInterface, riid, out);
	CALL(&self->ITfInputProcessorProfiles_iface, Release);
	return result;
}

/* A thread that begins with the text services starts the service the user chose for its language, and one that ends stops it. */
void start_default_service(void)
{
	WCHAR path[128];
	CLSID class;
	GUID profile;
	active_profile *const now = active();
	const LANGID language = current_language();
	default_path(language, &keyboard_category, path);
	if (!now || now->service || !read_guid(HKEY_CURRENT_USER, path, L"Default", &class) || !read_guid(HKEY_CURRENT_USER, path, L"Profile", &profile) ||
		IsEqualGUID(&class, &(GUID){0}) || !enabled(&class, language, &profile) || FAILED(start_service(now, &class)))
		return;
	now->language = language;
	now->class = class;
	now->profile = profile;
}

void stop_active_service(void)
{
	active_profile *const now = active();
	if (!now)
		return;
	stop_service(now);
	TlsSetValue(slot, NULL);
	FREE(now);
}
