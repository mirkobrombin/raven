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
