/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: what the registry says of a kind of file, an address or a program: the class it belongs to, the command that
 * opens it, the names to show and its icon. */
#undef _WIN32_WINNT
#undef NTDDI_VERSION
#define _WIN32_WINNT 0x0a00
#define NTDDI_VERSION 0x0a000000
#include "items.h"
#include "association.h"

#define NO_ASSOCIATION HRESULT_FROM_WIN32(ERROR_NO_ASSOCIATION)

typedef struct {
	IQueryAssociations face;
	LONG references;
	/* The key of the extension or of the address itself, that of the class it names, and the one that stands behind every class. */
	HKEY kind, class, base;
	WCHAR progid[MAX_PATH];
} association;

static const WCHAR extensions[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\",
	addresses[] = L"Software\\Microsoft\\Windows\\Shell\\Associations\\UrlAssociations\\";

/* A text of a key, on the heap; NULL when there is none or it is empty. */
static WCHAR *text_of(HKEY key, const WCHAR *path, const WCHAR *name)
{
	DWORD size = 0;
	if (!key || RegGetValueW(key, path, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, NULL, NULL, &size))
		return NULL;
	WCHAR *const text = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size + sizeof(WCHAR));
	if (text && !RegGetValueW(key, path, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, NULL, text, &size) && *text)
		return text;
	HeapFree(GetProcessHeap(), 0, text);
	return NULL;
}

static void drop(WCHAR *text)
{
	if (text)
		HeapFree(GetProcessHeap(), 0, text);
}

static HKEY open_key(HKEY parent, const WCHAR *path)
{
	HKEY key = NULL;
	return !parent || RegOpenKeyExW(parent, path, 0, KEY_READ, &key) ? NULL : key;
}

static HKEY open_joined(HKEY parent, const WCHAR *first, const WCHAR *second)
{
	WCHAR path[2 * MAX_PATH];
	if (lstrlenW(first) + lstrlenW(second) >= (int)ARRAYSIZE(path))
		return NULL;
	lstrcpyW(path, first);
	lstrcatW(path, second);
	return open_key(parent, path);
}

/* The class a person chose for a kind of file or address, or the one its key names. */
static BOOL class_named(association *self, const WCHAR *settings, const WCHAR *name, BOOL ignore_choice)
{
	WCHAR *text = NULL;
	const HKEY chosen = ignore_choice ? NULL : open_joined(HKEY_CURRENT_USER, settings, name);
	if (chosen) {
		text = text_of(chosen, L"UserChoice", L"ProgId");
		RegCloseKey(chosen);
	}
	if (!text && settings == extensions)
		text = text_of(self->kind, NULL, NULL);
	if (!text)
		return FALSE;
	copy_text(self->progid, ARRAYSIZE(self->progid), text);
	drop(text);
	return (self->class = open_key(HKEY_CLASSES_ROOT, self->progid)) != NULL;
}

static void close_keys(association *self)
{
	if (self->class && self->class != self->kind)
		RegCloseKey(self->class);
	if (self->kind)
		RegCloseKey(self->kind);
	if (self->base)
		RegCloseKey(self->base);
	self->kind = self->class = self->base = NULL;
	self->progid[0] = 0;
}

static HRESULT WINAPI association_query(IQueryAssociations *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!IsEqualIID(iid, &IID_IUnknown) && !IsEqualIID(iid, &IID_IQueryAssociations))
		return E_NOINTERFACE;
	*out = face;
	InterlockedIncrement(&((association *)face)->references);
	return S_OK;
}

static ULONG WINAPI association_reference(IQueryAssociations *face) { return InterlockedIncrement(&((association *)face)->references); }

static ULONG WINAPI association_release(IQueryAssociations *face)
{
	association *const self = (association *)face;
	const LONG left = InterlockedDecrement(&self->references);
	if (!left) {
		close_keys(self);
		HeapFree(GetProcessHeap(), 0, self);
	}
	return left;
}

static HRESULT WINAPI association_init(IQueryAssociations *face, ASSOCF flags, LPCWSTR name, HKEY key, HWND window)
{
	association *const self = (association *)face;
	close_keys(self);
	if (!name && !key)
		return E_INVALIDARG;
	if (!name) {
		self->kind = open_key(key, NULL);
		self->class = self->kind;
		return self->class ? S_OK : NO_ASSOCIATION;
	}
	if (flags & ASSOCF_INIT_DEFAULTTOSTAR)
		self->base = open_key(HKEY_CLASSES_ROOT, L"*");
	else if (flags & ASSOCF_INIT_DEFAULTTOFOLDER)
		self->base = open_key(HKEY_CLASSES_ROOT, L"Folder");
	if (flags & ASSOCF_OPEN_BYEXENAME) {
		self->kind = open_joined(HKEY_CLASSES_ROOT, L"Applications\\", file_part(name));
		self->class = self->kind;
		return self->class || self->base ? S_OK : NO_ASSOCIATION;
	}
	if (*name == L'{') {
		self->kind = open_joined(HKEY_CLASSES_ROOT, L"CLSID\\", name);
		WCHAR *const progid = (flags & ASSOCF_INIT_NOREMAPCLSID) ? NULL : text_of(self->kind, L"ProgID", NULL);
		if (progid) {
			copy_text(self->progid, ARRAYSIZE(self->progid), progid);
			self->class = open_key(HKEY_CLASSES_ROOT, progid);
			drop(progid);
		}
	} else {
		const WCHAR *extension = NULL;
		if (*name == L'.')
			extension = name;
		else if (is_absolute(name))
			for (const WCHAR *at = file_part(name); *at; ++at)
				if (*at == L'.')
					extension = at;
		if (is_absolute(name) && !extension)
			return self->base ? S_OK : NO_ASSOCIATION;
		self->kind = open_key(HKEY_CLASSES_ROOT, extension ? extension : name);
		if (extension)
			class_named(self, extensions, extension, flags & ASSOCF_NOUSERSETTINGS);
		else if (!class_named(self, addresses, name, flags & ASSOCF_NOUSERSETTINGS))
			copy_text(self->progid, ARRAYSIZE(self->progid), name);
	}
	if (!self->class)
		self->class = self->kind;
	return self->class || self->base ? S_OK : NO_ASSOCIATION;
}
