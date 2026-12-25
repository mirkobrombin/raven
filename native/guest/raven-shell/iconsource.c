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

static HRESULT WINAPI wide_location(wide_icon *face, UINT flags, PWSTR file, UINT room, int *index, UINT *result)
{
	icon_source *const self = (icon_source *)face;
	const UINT wanted = flags & GIL_DEFAULTICON ? DEFAULT_ICON : (flags & GIL_FORSHORTCUT) && self->icons[SHORTCUT_ICON].file[0] ? SHORTCUT_ICON :
		(flags & GIL_OPENICON) && self->icons[OPEN_ICON].file[0] ? OPEN_ICON : NORMAL_ICON;
	if (!file || !room || !index)
		return E_INVALIDARG;
	const UINT which = self->icons[wanted].file[0] ? wanted : self->icons[NORMAL_ICON].file[0] ? NORMAL_ICON : DEFAULT_ICON;
	WCHAR text[MAX_PATH];
	DWORD size = sizeof text;
	if (result)
		*result = self->flags;
	if (which != DEFAULT_ICON || self->icons[which].file[0]) {
		if ((UINT)lstrlenW(self->icons[which].file) >= room)
			return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
		lstrcpyW(file, self->icons[which].file);
		*index = self->icons[which].index;
		return S_OK;
	}
	if (self->key && !RegGetValueW(self->key, L"DefaultIcon", NULL, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, NULL, text, &size) &&
		icon_text(text, file, room, index))
		return S_OK;
	/* What has no icon of its own is drawn by Extract, from the pictures of the shell. */
	lstrcpynW(file, self->directory ? L"folder" : L"file", room);
	*index = 0;
	if (result)
		*result = self->flags | GIL_NOTFILENAME;
	return S_OK;
}

static HRESULT WINAPI wide_extract(wide_icon *face, PCWSTR file, UINT index, HICON *large, HICON *small, UINT size)
{
	icon_source *const self = (icon_source *)face;
	HICON first = NULL, second = NULL;
	const int picture = self->directory ? ICON_FOLDER : ICON_FILE;
	if (file && is_absolute(file))
		shell_icons(file, (int)index, large ? &first : NULL, small ? &second : NULL, 1);
	if (large)
		*large = first ? first : system_icon(picture, FALSE);
	if (small)
		*small = second ? second : system_icon(picture, TRUE);
	return S_OK;
}

static const wide_icon_table wide_table = {wide_query, wide_reference, wide_release, wide_location, wide_extract};

static HRESULT WINAPI narrow_query(narrow_icon *face, REFIID iid, void **out) { return wide_query(&FROM_NARROW(face)->wide, iid, out); }
static ULONG WINAPI narrow_reference(narrow_icon *face) { return wide_reference(&FROM_NARROW(face)->wide); }
static ULONG WINAPI narrow_release(narrow_icon *face) { return wide_release(&FROM_NARROW(face)->wide); }

static HRESULT WINAPI narrow_location(narrow_icon *face, UINT flags, PSTR file, UINT room, int *index, UINT *result)
{
	WCHAR wide[MAX_PATH];
	const HRESULT status = file ? wide_location(&FROM_NARROW(face)->wide, flags, wide, MAX_PATH, index, result) : E_INVALIDARG;
	return status == S_OK && !WideCharToMultiByte(CP_ACP, 0, wide, -1, file, room, NULL, NULL) ? HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER) : status;
}

static HRESULT WINAPI narrow_extract(narrow_icon *face, PCSTR file, UINT index, HICON *large, HICON *small, UINT size)
{
	WCHAR wide[MAX_PATH];
	if (file && !MultiByteToWideChar(CP_ACP, 0, file, -1, wide, MAX_PATH))
		return E_INVALIDARG;
	return wide_extract(&FROM_NARROW(face)->wide, file ? wide : NULL, index, large, small, size);
}

static const narrow_icon_table narrow_table = {narrow_query, narrow_reference, narrow_release, narrow_location, narrow_extract};

static HRESULT WINAPI setup_query(IDefaultExtractIconInit *face, REFIID iid, void **out) { return wide_query(&FROM_SETUP(face)->wide, iid, out); }
static ULONG WINAPI setup_reference(IDefaultExtractIconInit *face) { return wide_reference(&FROM_SETUP(face)->wide); }
static ULONG WINAPI setup_release(IDefaultExtractIconInit *face) { return wide_release(&FROM_SETUP(face)->wide); }

static HRESULT WINAPI setup_flags(IDefaultExtractIconInit *face, UINT flags)
{
	FROM_SETUP(face)->flags = flags;
	return S_OK;
}

static HRESULT WINAPI setup_key(IDefaultExtractIconInit *face, HKEY key)
{
	icon_source *const self = FROM_SETUP(face);
	if (self->key)
		RegCloseKey(self->key);
	self->key = NULL;
	return key && RegOpenKeyExW(key, NULL, 0, KEY_READ, &self->key) ? E_FAIL : S_OK;
}

static HRESULT set_icon(icon_source *self, UINT which, const WCHAR *file, int index)
{
	if (file && lstrlenW(file) >= MAX_PATH)
		return E_INVALIDARG;
	lstrcpyW(self->icons[which].file, file ? file : L"");
	self->icons[which].index = index;
	return S_OK;
}

static HRESULT WINAPI setup_normal(IDefaultExtractIconInit *face, LPCWSTR file, int index) { return set_icon(FROM_SETUP(face), NORMAL_ICON, file, index); }
static HRESULT WINAPI setup_open(IDefaultExtractIconInit *face, LPCWSTR file, int index) { return set_icon(FROM_SETUP(face), OPEN_ICON, file, index); }
static HRESULT WINAPI setup_shortcut(IDefaultExtractIconInit *face, LPCWSTR file, int index) { return set_icon(FROM_SETUP(face), SHORTCUT_ICON, file, index); }
static HRESULT WINAPI setup_default(IDefaultExtractIconInit *face, LPCWSTR file, int index) { return set_icon(FROM_SETUP(face), DEFAULT_ICON, file, index); }

static const IDefaultExtractIconInitVtbl setup_table = {setup_query, setup_reference, setup_release, setup_flags, setup_key, setup_normal, setup_open,
	setup_shortcut, setup_default};

static icon_source *make_source(void)
{
	icon_source *const self = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *self);
	if (self) {
		self->wide.lpVtbl = (wide_icon_table *)&wide_table;
		self->narrow.lpVtbl = (narrow_icon_table *)&narrow_table;
		self->setup.lpVtbl = (IDefaultExtractIconInitVtbl *)&setup_table;
		self->references = 1;
	}
	return self;
}

HRESULT WINAPI SHCreateDefaultExtractIcon(REFIID iid, void **out)
{
	icon_source *const self = make_source();
	if (!self)
		return E_OUTOFMEMORY;
	const HRESULT status = wide_query(&self->wide, iid, out);
	wide_release(&self->wide);
	return status;
}

/* A program and an icon show their own; any other file the icon of its class, where %1 stands for the file. */
HRESULT raven_path_icon(const WCHAR *path, REFIID iid, void **out)
{
	icon_source *const self = make_source();
	const DWORD attributes = GetFileAttributesW(path);
	const WCHAR *extension = NULL;
	WCHAR text[MAX_PATH];
	DWORD room = MAX_PATH;
	IQueryAssociations *class;
	if (!self)
		return E_OUTOFMEMORY;
	self->directory = attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
	self->flags = GIL_PERCLASS;
	for (const WCHAR *at = file_part(path); *at; ++at)
		if (*at == L'.')
			extension = at;
	if (!self->directory && extension && (!lstrcmpiW(extension, L".exe") || !lstrcmpiW(extension, L".ico"))) {
		self->flags = GIL_PERINSTANCE;
		if (shell_icons(path, -1, NULL, NULL, 0))
			set_icon(self, NORMAL_ICON, path, 0);
	} else if (SUCCEEDED(raven_association(&IID_IQueryAssociations, (void **)&class))) {
		if (SUCCEEDED(class->lpVtbl->Init(class, 0, self->directory ? L"Folder" : path, NULL, NULL)) &&
			SUCCEEDED(class->lpVtbl->GetString(class, 0, ASSOCSTR_DEFAULTICON, NULL, text, &room))) {
			if (!lstrcmpW(text, L"%1"))
				set_icon(self, NORMAL_ICON, path, 0);
			else
				icon_text(text, self->icons[NORMAL_ICON].file, MAX_PATH, &self->icons[NORMAL_ICON].index);
		}
		class->lpVtbl->Release(class);
	}
	const HRESULT status = wide_query(&self->wide, iid, out);
	wide_release(&self->wide);
	return status;
}
