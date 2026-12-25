/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell automation component: Folder and FolderItems. */
#include "shelldisp.h"

typedef struct {
	thing base;
	place *where;
} folder;

typedef struct {
	thing base;
	places list;
} items;

static HRESULT WINAPI give_application(void *self, IDispatch **out) { return out ? shell_create(out) : E_INVALIDARG; }
static HRESULT WINAPI give_no_parent(void *self, IDispatch **out) { return out ? *out = NULL, E_NOTIMPL : E_INVALIDARG; }

/* ---- what a list or a folder does with files ---- */

static HRESULT file_operation(UINT kind, const WCHAR *from, const WCHAR *to, FILEOP_FLAGS flags)
{
	WCHAR *const doubled = allocate(((SIZE_T)lstrlenW(from) + 2) * sizeof(WCHAR)), *const target = allocate(((SIZE_T)lstrlenW(to) + 2) * sizeof(WCHAR));
	SHFILEOPSTRUCTW how = {NULL, kind, doubled, target, flags};
	HRESULT status = E_OUTOFMEMORY;
	if (doubled && target) {
		lstrcpyW(doubled, from);
		lstrcpyW(target, to);
		status = SHFileOperationW(&how) ? E_FAIL : S_OK;
	}
	release_memory(doubled);
	release_memory(target);
	return status;
}

static HRESULT bring_one(const place *where, const place *what, BOOL move, FILEOP_FLAGS flags)
{
	WCHAR *const target = place_path(where), *const source = place_path(what);
	HRESULT status = E_OUTOFMEMORY;
	if (target && source) {
		if (where->archive) {
			status = what->item ? archive_add(where->archive, where->inner, source) : E_NOTIMPL;
			if (SUCCEEDED(status) && move)
				status = file_operation(FO_DELETE, source, L"", flags | FOF_NOCONFIRMATION);
		} else if (!what->item) {
			status = archive_extract(what, target);
		} else {
			status = file_operation(move ? FO_MOVE : FO_COPY, source, target, flags);
		}
	}
	release_memory(target);
	release_memory(source);
	return status;
}

/* Copies or moves what the value means, one thing or all of a list, here. */
static HRESULT bring(const folder *self, const VARIANT *value, const VARIANT *options, BOOL move)
{
	const FILEOP_FLAGS flags = (FILEOP_FLAGS)given_number(options, 0);
	const VARIANT *const plain = value->vt == (VT_BYREF | VT_VARIANT) ? value->pvarVal : value;
	const places *const list = plain->vt == VT_DISPATCH || plain->vt == VT_UNKNOWN ? items_places(plain->punkVal) : NULL;
	int index;
	place *one;
	if (list) {
		for (index = 0; index < list->count; ++index)
			bring_one(self->where, list->all[index], move, flags);
		return S_OK;
	}
	if (!(one = place_of(value)))
		return S_FALSE;
	bring_one(self->where, one, move, flags);
	place_free(one);
	/* How it went is for the one at the screen: a script hears nothing of it. */
	return S_OK;
}

/* ---- Folder ---- */

static HRESULT WINAPI folder_Title(folder *self, BSTR *out)
{
	WCHAR *const name = self->where->inner && !*self->where->inner ? text_of(PathFindFileNameW(self->where->archive)) : place_name(self->where, TRUE);
	const HRESULT status = give_text(out, name);
	release_memory(name);
	return status;
}

static HRESULT WINAPI folder_ParentFolder(folder *self, IDispatch **out)
{
	place *parent;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	parent = place_parent(self->where);
	return parent ? folder_create(parent, out) : S_FALSE;
}

static HRESULT WINAPI folder_Items(folder *self, IDispatch **out)
{
	places list = {0};
	if (!out)
		return E_INVALIDARG;
	place_children(self->where, FALSE, &list);
	return items_create(&list, out);
}

static HRESULT WINAPI folder_ParseName(folder *self, BSTR name, IDispatch **out)
{
	place *found;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!name || !*name)
		return S_FALSE;
	found = place_child(self->where, name);
	return found ? item_create(found, out) : S_FALSE;
}

static HRESULT WINAPI folder_NewFolder(folder *self, BSTR name, VARIANT options)
{
	WCHAR *const base = place_path(self->where), *const path = base && name ? joined(base, L'\\', name) : NULL;
	HRESULT status = !name || !*name ? E_INVALIDARG : !path ? E_OUTOFMEMORY : self->where->archive ? E_NOTIMPL : S_OK;
	if (SUCCEEDED(status) && !CreateDirectoryW(path, NULL))
		status = HRESULT_FROM_WIN32(GetLastError());
	release_memory(base);
	release_memory(path);
	return status;
}

static HRESULT WINAPI folder_MoveHere(folder *self, VARIANT what, VARIANT options) { return bring(self, &what, &options, TRUE); }
static HRESULT WINAPI folder_CopyHere(folder *self, VARIANT what, VARIANT options) { return bring(self, &what, &options, FALSE); }

static void date_text(const FILETIME *when, WCHAR *out, int capacity)
{
	FILETIME local;
	SYSTEMTIME parts;
	int length;
	*out = 0;
	if ((!when->dwLowDateTime && !when->dwHighDateTime) || !FileTimeToLocalFileTime(when, &local) || !FileTimeToSystemTime(&local, &parts))
		return;
	length = GetDateFormatW(LOCALE_USER_DEFAULT, DATE_SHORTDATE, &parts, NULL, out, capacity);
	if (length > 0) {
		out[length - 1] = L' ';
		GetTimeFormatW(LOCALE_USER_DEFAULT, TIME_NOSECONDS, &parts, NULL, out + length, capacity - length);
	}
}

enum { COLUMN_NAME, COLUMN_SIZE, COLUMN_TYPE, COLUMN_CHANGED, COLUMN_CREATED, COLUMN_USED, COLUMN_ATTRIBUTES };

static HRESULT WINAPI folder_GetDetailsOf(folder *self, VARIANT what, int column, BSTR *out)
{
	static const WCHAR *const titles[] = {L"Name", L"Size", L"Item type", L"Date modified", L"Date created", L"Date accessed", L"Attributes"};
	static const struct {
		DWORD attribute;
		WCHAR letter;
	} letters[] = {{FILE_ATTRIBUTE_READONLY, L'R'}, {FILE_ATTRIBUTE_HIDDEN, L'H'}, {FILE_ATTRIBUTE_SYSTEM, L'S'}, {FILE_ATTRIBUTE_DIRECTORY, L'D'}, {FILE_ATTRIBUTE_ARCHIVE, L'A'}};
	WIN32_FILE_ATTRIBUTE_DATA details;
	WCHAR text[MAX_PATH] = L"", *name;
	place *one;
	UINT index, at = 0;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (column < 0 || column >= (int)ARRAYSIZE(titles))
		return give_text(out, L"");
	/* Without an item, for which scripts pass null or a number, it is the title of the column. */
	if (what.vt == VT_I2 || what.vt == VT_I4 || !(one = place_of(&what)))
		return give_text(out, titles[column]);
	place_details(one, &details);
	switch (column) {
	case COLUMN_NAME:
		name = place_name(one, TRUE);
		lstrcpynW(text, name ? name : L"", MAX_PATH);
		release_memory(name);
		break;
	case COLUMN_SIZE:
		if (!one->folder)
			StrFormatKBSizeW((LONGLONG)details.nFileSizeHigh << 32 | details.nFileSizeLow, text, MAX_PATH);
		break;
	case COLUMN_TYPE:
		place_kind(one, text, MAX_PATH);
		break;
	case COLUMN_ATTRIBUTES:
		for (index = 0; index < ARRAYSIZE(letters); ++index)
			if (details.dwFileAttributes & letters[index].attribute)
				text[at++] = letters[index].letter;
		break;
	default:
		date_text(column == COLUMN_CHANGED ? &details.ftLastWriteTime : column == COLUMN_CREATED ? &details.ftCreationTime : &details.ftLastAccessTime, text, MAX_PATH);
	}
	place_free(one);
	return give_text(out, text);
}

static HRESULT WINAPI folder_Self(folder *self, IDispatch **out) { return out ? item_create(place_copy(self->where), out) : E_INVALIDARG; }

/* It is always there, never away with a server. */
static HRESULT WINAPI folder_OfflineStatus(folder *self, LONG *out) { return out ? *out = -1, S_OK : E_INVALIDARG; }
static HRESULT WINAPI folder_Synchronize(folder *self) { return S_OK; }
static HRESULT WINAPI folder_barricade(folder *self, VARIANT_BOOL *out) { return out ? *out = VARIANT_FALSE, S_OK : E_INVALIDARG; }
static HRESULT WINAPI folder_set_barricade(folder *self, VARIANT_BOOL value) { return S_OK; }

static void *const folder_methods[] = {BASE, folder_Title, give_application, give_no_parent, folder_ParentFolder, folder_Items, folder_ParseName, folder_NewFolder,
	folder_MoveHere, folder_CopyHere, folder_GetDetailsOf, folder_Self, folder_OfflineStatus, folder_Synchronize, folder_barricade, folder_Synchronize, folder_barricade,
	folder_set_barricade};

static const member folder_members[] = {{L"Title", 7, DISPATCH_PROPERTYGET, "", 's'}, {L"Application", 8, DISPATCH_PROPERTYGET, "", 'u'},
	{L"Parent", 9, DISPATCH_PROPERTYGET, "", 'u'}, {L"ParentFolder", 10, DISPATCH_PROPERTYGET, "", 'u'}, {L"Items", 11, DISPATCH_METHOD, "", 'u'},
	{L"ParseName", 12, DISPATCH_METHOD, "s", 'u'}, {L"NewFolder", 13, DISPATCH_METHOD, "sv", 0, 1}, {L"MoveHere", 14, DISPATCH_METHOD, "vv", 0, 1},
	{L"CopyHere", 15, DISPATCH_METHOD, "vv", 0, 1}, {L"GetDetailsOf", 16, DISPATCH_METHOD, "vl", 's'}, {L"Self", 17, DISPATCH_PROPERTYGET, "", 'u'},
	{L"OfflineStatus", 18, DISPATCH_PROPERTYGET, "", 'l'}, {L"Synchronize", 19, DISPATCH_METHOD, "", 0}, {L"HaveToShowWebViewBarricade", 20, DISPATCH_PROPERTYGET, "", 'b'},
	{L"DismissedWebViewBarricade", 21, DISPATCH_METHOD, "", 0}, {L"ShowWebViewBarricade", 22, DISPATCH_PROPERTYGET, "", 'b'},
	{L"ShowWebViewBarricade", 23, DISPATCH_PROPERTYPUT, "b", 0}};

static void folder_end(thing *self) { place_free(((folder *)self)->where); }

static const thing_kind folder_kind = {{&IID_Folder, &IID_Folder2, &IID_Folder3}, folder_members, ARRAYSIZE(folder_members), folder_end, NULL, L"Title", .type = L"Folder3"};

HRESULT folder_create(place *where, IDispatch **out)
{
	folder *const made = where ? thing_new(sizeof *made, folder_methods, &folder_kind) : NULL;
	*out = (IDispatch *)made;
	if (!made) {
		place_free(where);
		return E_OUTOFMEMORY;
	}
	made->where = where;
	return S_OK;
}

const place *folder_place(IUnknown *object)
{
	return object && *(void *const *)object == (const void *)folder_methods ? ((const folder *)object)->where : NULL;
}

/* ---- FolderItems ---- */

static HRESULT WINAPI items_Count(items *self, LONG *out) { return out ? *out = self->list.count, S_OK : E_INVALIDARG; }

static HRESULT WINAPI items_Item(items *self, VARIANT which, IDispatch **out)
{
	const WCHAR *const name = given_text(&which);
	const LONG index = name ? -1 : given_number(&which, -1);
	int at;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!name)
		return index >= 0 && index < self->list.count ? item_create(place_copy(self->list.all[index]), out) : S_FALSE;
	for (at = 0; at < self->list.count; ++at) {
		WCHAR *const own = place_name(self->list.all[at], FALSE);
		const BOOL same = own && !lstrcmpiW(own, name);
		release_memory(own);
		if (same)
			return item_create(place_copy(self->list.all[at]), out);
	}
	return S_FALSE;
}

static HRESULT WINAPI items_NewEnum(items *self, IUnknown **out)
{
	IDispatch **const all = allocate((SIZE_T)(self->list.count + 1) * sizeof *all);
	int index;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!all)
		return E_OUTOFMEMORY;
	for (index = 0; index < self->list.count; ++index)
		if (FAILED(item_create(place_copy(self->list.all[index]), &all[index])))
			break;
	return list_objects(all, index, out);
}

static HRESULT WINAPI items_InvokeVerbEx(items *self, VARIANT verb, VARIANT arguments)
{
	int index;
	for (index = 0; index < self->list.count; ++index)
		run_verb(self->list.all[index], given_text(&verb), given_text(&arguments));
	return S_OK;
}

/* Keeps folders, others or what is hidden, and of those the names that fit. */
static HRESULT WINAPI items_Filter(items *self, LONG flags, BSTR names)
{
	int index, kept = 0;
	for (index = 0; index < self->list.count; ++index) {
		place *const one = self->list.all[index];
		WCHAR *const name = place_name(one, FALSE);
		const BOOL stays = (one->folder ? flags & SHCONTF_FOLDERS : flags & SHCONTF_NONFOLDERS) && (!names || !*names || (name && PathMatchSpecW(name, names)));
		release_memory(name);
		if (stays)
			self->list.all[kept++] = one;
		else
			place_free(one);
	}
	self->list.count = kept;
	return S_OK;
}

static HRESULT WINAPI items_Verbs(items *self, IDispatch **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	return self->list.count ? verbs_create(self->list.all[0], out) : S_FALSE;
}

static void *const items_methods[] = {BASE, items_Count, give_application, give_no_parent, items_Item, items_NewEnum, items_InvokeVerbEx, items_Filter, items_Verbs};

static const member items_members[] = {{L"Count", 7, DISPATCH_PROPERTYGET, "", 'l'}, {L"Application", 8, DISPATCH_PROPERTYGET, "", 'u'},
	{L"Parent", 9, DISPATCH_PROPERTYGET, "", 'u'}, {L"Item", 10, DISPATCH_METHOD, "v", 'u', 1}, {L"_NewEnum", 11, DISPATCH_METHOD, "", 'u'},
	{L"InvokeVerbEx", 12, DISPATCH_METHOD, "vv", 0, 2}, {L"Filter", 13, DISPATCH_METHOD, "ls", 0}, {L"Verbs", 14, DISPATCH_PROPERTYGET, "", 'u'}};

static void items_end(thing *self) { places_free(&((items *)self)->list); }

static const thing_kind items_kind = {{&IID_FolderItems, &IID_FolderItems2, &IID_FolderItems3}, items_members, ARRAYSIZE(items_members), items_end, .type = L"FolderItems3"};

HRESULT items_create(places *list, IDispatch **out)
{
	items *const made = thing_new(sizeof *made, items_methods, &items_kind);
	*out = (IDispatch *)made;
	if (!made) {
		places_free(list);
		return E_OUTOFMEMORY;
	}
	made->list = *list;
	return S_OK;
}

const places *items_places(IUnknown *object)
{
	return object && *(void *const *)object == (const void *)items_methods ? &((const items *)object)->list : NULL;
}
