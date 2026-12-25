/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: where the icon of a file comes from, for the objects that tell it and draw it. */
#include "association.h"

/* IExtractIcon for each kind of text: the headers of mingw-w64 leave out the methods it has from IUnknown. */
typedef struct wide_icon wide_icon;
typedef struct {
	HRESULT (WINAPI *QueryInterface)(wide_icon *, REFIID, void **);
	ULONG (WINAPI *AddRef)(wide_icon *);
	ULONG (WINAPI *Release)(wide_icon *);
	HRESULT (WINAPI *GetIconLocation)(wide_icon *, UINT, PWSTR, UINT, int *, UINT *);
	HRESULT (WINAPI *Extract)(wide_icon *, PCWSTR, UINT, HICON *, HICON *, UINT);
} wide_icon_table;
struct wide_icon { const wide_icon_table *lpVtbl; };
typedef struct narrow_icon narrow_icon;
typedef struct {
	HRESULT (WINAPI *QueryInterface)(narrow_icon *, REFIID, void **);
	ULONG (WINAPI *AddRef)(narrow_icon *);
	ULONG (WINAPI *Release)(narrow_icon *);
	HRESULT (WINAPI *GetIconLocation)(narrow_icon *, UINT, PSTR, UINT, int *, UINT *);
	HRESULT (WINAPI *Extract)(narrow_icon *, PCSTR, UINT, HICON *, HICON *, UINT);
} narrow_icon_table;
struct narrow_icon { const narrow_icon_table *lpVtbl; };

typedef struct {
	wide_icon wide;
	narrow_icon narrow;
	IDefaultExtractIconInit setup;
	LONG references;
	UINT flags;
	HKEY key;
	/* The usual icon, the one of an open folder, of a shortcut and the one that stands in for them. */
	struct { WCHAR file[MAX_PATH]; int index; } icons[4];
	BOOL directory;
} icon_source;

enum { NORMAL_ICON, OPEN_ICON, SHORTCUT_ICON, DEFAULT_ICON };

#define FROM_NARROW(face) CONTAINING_RECORD(face, icon_source, narrow)
#define FROM_SETUP(face) CONTAINING_RECORD(face, icon_source, setup)

static HRESULT WINAPI wide_query(wide_icon *face, REFIID iid, void **out)
{
	icon_source *const self = (icon_source *)face;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IExtractIconW))
		*out = &self->wide;
	else if (IsEqualIID(iid, &IID_IExtractIconA))
		*out = &self->narrow;
	else if (IsEqualIID(iid, &IID_IDefaultExtractIconInit))
		*out = &self->setup;
	else
		return E_NOINTERFACE;
	InterlockedIncrement(&self->references);
	return S_OK;
}

static ULONG WINAPI wide_reference(wide_icon *face) { return InterlockedIncrement(&((icon_source *)face)->references); }

static ULONG WINAPI wide_release(wide_icon *face)
{
	icon_source *const self = (icon_source *)face;
	const LONG left = InterlockedDecrement(&self->references);
	if (!left) {
		if (self->key)
			RegCloseKey(self->key);
		HeapFree(GetProcessHeap(), 0, self);
	}
	return left;
}

/* An icon as the registry writes it: a file, a comma and its index, or the negative of its identifier. */
static BOOL icon_text(const WCHAR *text, WCHAR *file, UINT room, int *index)
{
	WCHAR path[MAX_PATH];
	if (!ExpandEnvironmentStringsW(text, path, MAX_PATH))
		return FALSE;
	*index = PathParseIconLocationW(path);
	PathUnquoteSpacesW(path);
	if (!path[0] || (UINT)lstrlenW(path) >= room)
		return FALSE;
	lstrcpyW(file, path);
	return TRUE;
}
