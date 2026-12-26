/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: which program opens what by default (CLSID_ApplicationAssociationRegistration). The user's choice of an extension
 * or a protocol stands under Explorer's keys, the machine's in the classes; a program lists what it can open under its capabilities, which
 * RegisteredApplications names. */
#include "object.h"

#define KIND_ROOM 512

typedef struct {
	Object object;
	Face face;
} Defaults;

static BOOL read_text(HKEY root, const WCHAR *key, const WCHAR *name, WCHAR *out, DWORD characters)
{
	DWORD size = characters * sizeof(WCHAR);
	return !RegGetValueW(root, key, name, RRF_RT_REG_SZ, NULL, out, &size) && *out;
}

/* The key that holds what the user chose for an extension or a protocol. */
static void choice_key(const WCHAR *what, ASSOCIATIONTYPE type, WCHAR *out)
{
	if (type == AT_URLPROTOCOL)
		wnsprintfW(out, KIND_ROOM, L"Software\\Microsoft\\Windows\\Shell\\Associations\\UrlAssociations\\%ls\\UserChoice", what);
	else
		wnsprintfW(out, KIND_ROOM, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\%ls\\UserChoice", what);
	out[KIND_ROOM - 1] = 0;
}

static BOOL machine_default(const WCHAR *what, ASSOCIATIONTYPE type, WCHAR *out)
{
	WCHAR key[KIND_ROOM], extension[64];
	switch (type) {
	case AT_FILEEXTENSION:
		return read_text(HKEY_CLASSES_ROOT, what, NULL, out, KIND_ROOM);
	case AT_URLPROTOCOL:
		/* A protocol is its own class. */
		if (RegGetValueW(HKEY_CLASSES_ROOT, what, L"URL Protocol", RRF_RT_ANY, NULL, NULL, NULL))
			return FALSE;
		lstrcpynW(out, what, KIND_ROOM);
		return TRUE;
	case AT_MIMETYPE:
		wnsprintfW(key, KIND_ROOM, L"MIME\\Database\\Content Type\\%ls", what);
		return read_text(HKEY_CLASSES_ROOT, key, L"Extension", extension, ARRAYSIZE(extension)) &&
			read_text(HKEY_CLASSES_ROOT, extension, NULL, out, KIND_ROOM);
	case AT_STARTMENUCLIENT:
		wnsprintfW(key, KIND_ROOM, L"Software\\Clients\\%ls", what);
		return read_text(HKEY_CURRENT_USER, key, NULL, out, KIND_ROOM) || read_text(HKEY_LOCAL_MACHINE, key, NULL, out, KIND_ROOM);
	default:
		return FALSE;
	}
}

static HRESULT current_default(const WCHAR *what, ASSOCIATIONTYPE type, ASSOCIATIONLEVEL level, WCHAR *out)
{
	WCHAR key[KIND_ROOM];
	if (!what || !*what || (type == AT_FILEEXTENSION && *what != L'.'))
		return E_INVALIDARG;
	if (level != AL_MACHINE && (type == AT_FILEEXTENSION || type == AT_URLPROTOCOL)) {
		choice_key(what, type, key);
		if (read_text(HKEY_CURRENT_USER, key, L"ProgId", out, KIND_ROOM))
			return S_OK;
		if (level == AL_USER)
			return HRESULT_FROM_WIN32(ERROR_NO_ASSOCIATION);
	}
	return machine_default(what, type, out) ? S_OK : HRESULT_FROM_WIN32(ERROR_NO_ASSOCIATION);
}

static HRESULT STDMETHODCALLTYPE defaults_current(IApplicationAssociationRegistration *face, LPCWSTR what, ASSOCIATIONTYPE type, ASSOCIATIONLEVEL level, LPWSTR *out)
{
	WCHAR found[KIND_ROOM];
	HRESULT status;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	status = current_default(what, type, level, found);
	if (SUCCEEDED(status) && !(*out = raven_text(found)))
		return E_OUTOFMEMORY;
	return status;
}

/* ---- what a program can open ---- */

/* The key with a program's capabilities, open. */
static HKEY capabilities_of(const WCHAR *application)
{
	static const HKEY roots[] = {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE};
	WCHAR path[KIND_ROOM];
	HKEY key;
	for (UINT at = 0; application && at < ARRAYSIZE(roots); ++at)
		if (read_text(roots[at], L"Software\\RegisteredApplications", application, path, KIND_ROOM))
			for (UINT under = 0; under < ARRAYSIZE(roots); ++under)
				if (!RegOpenKeyExW(roots[under], path, 0, KEY_READ, &key))
					return key;
	return NULL;
}

static const WCHAR *const lists[] = {[AT_FILEEXTENSION] = L"FileAssociations", [AT_URLPROTOCOL] = L"UrlAssociations",
	[AT_STARTMENUCLIENT] = L"StartMenu", [AT_MIMETYPE] = L"MimeAssociations"};

static HRESULT is_default(HKEY capabilities, const WCHAR *what, ASSOCIATIONTYPE type, ASSOCIATIONLEVEL level, WINBOOL *out)
{
	WCHAR own[KIND_ROOM], now[KIND_ROOM];
	*out = FALSE;
	if ((UINT)type >= ARRAYSIZE(lists))
		return E_INVALIDARG;
	if (!read_text(capabilities, lists[type], what, own, KIND_ROOM))
		return HRESULT_FROM_WIN32(ERROR_NO_ASSOCIATION);
	*out = SUCCEEDED(current_default(what, type, level, now)) && !lstrcmpiW(own, now);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE defaults_is(IApplicationAssociationRegistration *face, LPCWSTR what, ASSOCIATIONTYPE type, ASSOCIATIONLEVEL level,
	LPCWSTR application, WINBOOL *out)
{
	const HKEY capabilities = what && out ? capabilities_of(application) : NULL;
	HRESULT status;
	if (!capabilities)
		return what && out ? HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) : E_INVALIDARG;
	status = is_default(capabilities, what, type, level, out);
	RegCloseKey(capabilities);
	return status;
}

static HRESULT choose(HKEY capabilities, const WCHAR *what, ASSOCIATIONTYPE type)
{
	WCHAR own[KIND_ROOM], key[KIND_ROOM];
	LSTATUS failure;
	if ((UINT)type >= ARRAYSIZE(lists) || !read_text(capabilities, lists[type], what, own, KIND_ROOM))
		return HRESULT_FROM_WIN32(ERROR_NO_ASSOCIATION);
	const DWORD size = ((DWORD)lstrlenW(own) + 1) * sizeof(WCHAR);
	if (type == AT_FILEEXTENSION || type == AT_URLPROTOCOL) {
		choice_key(what, type, key);
		failure = RegSetKeyValueW(HKEY_CURRENT_USER, key, L"ProgId", REG_SZ, own, size);
	} else if (type == AT_STARTMENUCLIENT) {
		wnsprintfW(key, KIND_ROOM, L"Software\\Clients\\%ls", what);
		failure = RegSetKeyValueW(HKEY_CURRENT_USER, key, NULL, REG_SZ, own, size);
	} else {
		failure = ERROR_NOT_SUPPORTED;
	}
	return HRESULT_FROM_WIN32(failure);
}

/* Goes through all a program can open, to choose it for each or to ask whether it is chosen for all. */
static HRESULT every(HKEY capabilities, ASSOCIATIONLEVEL level, WINBOOL *all)
{
	WCHAR what[KIND_ROOM];
	HRESULT status = S_OK;
	for (UINT type = 0; type < ARRAYSIZE(lists); ++type) {
		HKEY list;
		if (RegOpenKeyExW(capabilities, lists[type], 0, KEY_READ, &list))
			continue;
		for (DWORD at = 0;; ++at) {
			DWORD length = KIND_ROOM;
			WINBOOL chosen;
			if (RegEnumValueW(list, at, what, &length, NULL, NULL, NULL, NULL))
				break;
			if (!all)
				status = choose(capabilities, what, (ASSOCIATIONTYPE)type);
			else if (FAILED(is_default(capabilities, what, (ASSOCIATIONTYPE)type, level, &chosen)) || !chosen)
				*all = FALSE;
		}
		RegCloseKey(list);
	}
	return status;
}

static HRESULT STDMETHODCALLTYPE defaults_is_all(IApplicationAssociationRegistration *face, ASSOCIATIONLEVEL level, LPCWSTR application, WINBOOL *out)
{
	const HKEY capabilities = out ? capabilities_of(application) : NULL;
	if (!capabilities)
		return out ? HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) : E_INVALIDARG;
	*out = TRUE;
	every(capabilities, level, out);
	RegCloseKey(capabilities);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE defaults_choose(IApplicationAssociationRegistration *face, LPCWSTR application, LPCWSTR what, ASSOCIATIONTYPE type)
{
	const HKEY capabilities = what ? capabilities_of(application) : NULL;
	HRESULT status;
	if (!capabilities)
		return what ? HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) : E_INVALIDARG;
	status = choose(capabilities, what, type);
	RegCloseKey(capabilities);
	SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
	return status;
}

static HRESULT STDMETHODCALLTYPE defaults_choose_all(IApplicationAssociationRegistration *face, LPCWSTR application)
{
	const HKEY capabilities = capabilities_of(application);
	HRESULT status;
	if (!capabilities)
		return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
	status = every(capabilities, AL_EFFECTIVE, NULL);
	RegCloseKey(capabilities);
	SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
	return status;
}

static HRESULT STDMETHODCALLTYPE defaults_clear(IApplicationAssociationRegistration *face)
{
	RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\Shell\\Associations\\UrlAssociations");
	RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts");
	SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL);
	return S_OK;
}

static const IApplicationAssociationRegistrationVtbl defaults_methods = {UNKNOWN_METHODS, defaults_current, defaults_is, defaults_is_all,
	defaults_choose, defaults_choose_all, defaults_clear};
static const FaceEntry defaults_faces[] = {FACE(Defaults, face, IID_IApplicationAssociationRegistration, defaults_methods), NO_FACE};

HRESULT raven_make_default_programs(REFIID iid, void **out)
{
	return raven_hand_out(raven_new_object(sizeof(Defaults), defaults_faces, NULL), iid, out);
}

/* The desktop's own settings choose programs for its files; a program that only wants to show the choice goes on. */
static HRESULT STDMETHODCALLTYPE settings_launch(IApplicationAssociationRegistrationUI *face, LPCWSTR application)
{
	return application ? S_OK : E_INVALIDARG;
}

static const IApplicationAssociationRegistrationUIVtbl settings_methods = {UNKNOWN_METHODS, settings_launch};
static const FaceEntry settings_faces[] = {FACE(Defaults, face, IID_IApplicationAssociationRegistrationUI, settings_methods), NO_FACE};

HRESULT raven_make_default_programs_window(REFIID iid, void **out)
{
	return raven_hand_out(raven_new_object(sizeof(Defaults), settings_faces, NULL), iid, out);
}
