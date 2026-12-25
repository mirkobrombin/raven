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
