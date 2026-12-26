/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell automation component: places, which are items of the shell or of an archive. */
#include "shelldisp.h"

/* ---- texts and values ---- */

WCHAR *joined(const WCHAR *first, WCHAR between, const WCHAR *second)
{
	const SIZE_T length = (SIZE_T)lstrlenW(first) + lstrlenW(second) + 2;
	WCHAR *const made = allocate(length * sizeof(WCHAR));
	if (!made)
		return NULL;
	lstrcpyW(made, first);
	if (*first && between && first[lstrlenW(first) - 1] != between) {
		made[lstrlenW(first)] = between;
		made[lstrlenW(first) + 1] = 0;
	}
	lstrcatW(made, second);
	return made;
}

WCHAR *text_of(const WCHAR *text) { return text ? joined(text, 0, L"") : NULL; }

static const VARIANT *behind(const VARIANT *value) { return value->vt == (VT_BYREF | VT_VARIANT) ? value->pvarVal : value; }

const WCHAR *given_text(const VARIANT *value)
{
	value = behind(value);
	return value->vt == VT_BSTR ? value->bstrVal : value->vt == (VT_BYREF | VT_BSTR) ? *value->pbstrVal : NULL;
}

LONG given_number(const VARIANT *value, LONG otherwise)
{
	VARIANT number;
	value = behind(value);
	VariantInit(&number);
	if (value->vt == VT_ERROR || value->vt == VT_EMPTY || FAILED(VariantChangeType(&number, (VARIANT *)value, 0, VT_I4)))
		return otherwise;
	return number.lVal;
}

/* ---- making ---- */

place *place_from(IShellItem *item)
{
	place *const made = allocate(sizeof *made);
	SFGAOF attributes = 0;
	WCHAR *path = NULL;
	if (!made)
		return NULL;
	IShellItem_AddRef(item);
	made->item = item;
	IShellItem_GetAttributes(item, SFGAO_FOLDER, &attributes);
	made->folder = (attributes & SFGAO_FOLDER) != 0;
	/* An archive is a folder as well as a file, seen from what is in it. */
	if (!made->folder && SUCCEEDED(IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &path)) && archive_file(path)) {
		made->archive = text_of(path);
		made->inner = text_of(L"");
	}
	CoTaskMemFree(path);
	return made;
}

place *place_inside(const WCHAR *archive, const WCHAR *inner, BOOL folder, UINT64 size)
{
	place *const made = allocate(sizeof *made);
	if (!made)
		return NULL;
	made->archive = text_of(archive);
	made->inner = text_of(inner);
	made->folder = folder;
	made->size = size;
	return made;
}

void place_free(place *self)
{
	if (!self)
		return;
	if (self->item)
		IShellItem_Release(self->item);
	release_memory(self->archive);
	release_memory(self->inner);
	release_memory(self);
}

place *place_copy(const place *self)
{
	return self->item ? place_from(self->item) : place_inside(self->archive, self->inner, self->folder, self->size);
}

place *place_named(const WCHAR *path)
{
	IShellItem *item;
	WCHAR *start, *end;
	place *found = NULL;
	if (!path || !*path)
		return NULL;
	if (SUCCEEDED(SHCreateItemFromParsingName(path, NULL, &IID_IShellItem, (void **)&item))) {
		found = place_from(item);
		IShellItem_Release(item);
		return found;
	}
	/* What is not there may be in an archive on the way. */
	if (!(start = text_of(path)))
		return NULL;
	for (end = start; *end && !found; ++end) {
		if (*end != L'\\')
			continue;
		*end = 0;
		if (archive_file(start)) {
			WCHAR *at;
			place *step = place_named(start);
			for (at = end + 1; step && *at;) {
				WCHAR *const next = StrChrW(at, L'\\');
				place *below;
				if (next)
					*next = 0;
				below = place_child(step, at);
				place_free(step);
				step = below;
				at = next ? next + 1 : at + lstrlenW(at);
			}
			found = step;
			break;
		}
		*end = L'\\';
	}
	release_memory(start);
	return found;
}

place *place_of(const VARIANT *value)
{
	const WCHAR *const text = given_text(value);
	value = behind(value);
	if (text)
		return place_named(text);
	if (value->vt == VT_DISPATCH || value->vt == VT_UNKNOWN) {
		const place *known;
		if (!value->punkVal)
			return NULL;
		known = item_place(value->punkVal);
		if (!known)
			known = folder_place(value->punkVal);
		return known ? place_copy(known) : NULL;
	} else {
		const LONG folder = given_number(value, -1);
		PIDLIST_ABSOLUTE list;
		IShellItem *item;
		place *found = NULL;
		if (folder < 0 || FAILED(SHGetSpecialFolderLocation(NULL, (int)folder, &list)))
			return NULL;
		if (SUCCEEDED(SHCreateItemFromIDList(list, &IID_IShellItem, (void **)&item))) {
			found = place_from(item);
			IShellItem_Release(item);
		}
		ILFree(list);
		return found;
	}
}

/* ---- where it is ---- */

WCHAR *place_path(const place *self)
{
	WCHAR *path = NULL, *made;
	if (self->item) {
		if (FAILED(IShellItem_GetDisplayName(self->item, SIGDN_DESKTOPABSOLUTEPARSING, &path)))
			return text_of(L"");
		made = text_of(path);
		CoTaskMemFree(path);
		return made;
	}
	if ((made = joined(self->archive, L'\\', self->inner)))
		for (path = made; *path; ++path)
			if (*path == L'/')
				*path = L'\\';
	return made;
}

WCHAR *place_name(const place *self, BOOL shown)
{
	WCHAR *name = NULL, *made;
	if (!self->item) {
		const WCHAR *const last = StrRChrW(self->inner, NULL, L'/');
		return text_of(last ? last + 1 : self->inner);
	}
	if (FAILED(IShellItem_GetDisplayName(self->item, shown ? SIGDN_NORMALDISPLAY : SIGDN_PARENTRELATIVEPARSING, &name)))
		return text_of(L"");
	made = text_of(name);
	CoTaskMemFree(name);
	return made;
}

place *place_parent(const place *self)
{
	IShellItem *parent;
	place *found;
	if (!self->item) {
		WCHAR *const inner = text_of(self->inner);
		WCHAR *const last = inner ? StrRChrW(inner, NULL, L'/') : NULL;
		if (last) {
			*last = 0;
			found = place_inside(self->archive, inner, TRUE, 0);
		} else {
			found = place_named(self->archive);
		}
		release_memory(inner);
		return found;
	}
	if (FAILED(IShellItem_GetParent(self->item, &parent)))
		return NULL;
	found = place_from(parent);
	IShellItem_Release(parent);
	return found;
}

void places_add(places *list, place *one)
{
	if (!one)
		return;
	if (list->count == list->room) {
		const int room = list->room ? list->room * 2 : 32;
		place **const grown = allocate(room * sizeof *grown);
		if (!grown) {
			place_free(one);
			return;
		}
		if (list->count)
			memcpy(grown, list->all, list->count * sizeof *grown);
		release_memory(list->all);
		list->all = grown;
		list->room = room;
	}
	list->all[list->count++] = one;
}

void places_free(places *list)
{
	while (list->count)
		place_free(list->all[--list->count]);
	release_memory(list->all);
	ZeroMemory(list, sizeof *list);
}

void place_children(const place *self, BOOL hidden, places *out)
{
	IEnumShellItems *walk;
	IShellItem *item;
	if (self->archive) {
		archive_children(self->archive, self->inner, out);
		return;
	}
	if (!self->folder || FAILED(IShellItem_BindToHandler(self->item, NULL, &BHID_EnumItems, &IID_IEnumShellItems, (void **)&walk)))
		return;
	while (IEnumShellItems_Next(walk, 1, &item, NULL) == S_OK) {
		SFGAOF attributes = 0;
		if (!hidden)
			IShellItem_GetAttributes(item, SFGAO_HIDDEN, &attributes);
		if (!(attributes & SFGAO_HIDDEN))
			places_add(out, place_from(item));
		IShellItem_Release(item);
	}
	IEnumShellItems_Release(walk);
}

place *place_child(const place *self, const WCHAR *name)
{
	WCHAR *path, *folder;
	place *found = NULL;
	if (!name || !*name)
		return NULL;
	if (self->archive) {
		places all = {0};
		int index;
		archive_children(self->archive, self->inner, &all);
		for (index = 0; index < all.count && !found; ++index) {
			WCHAR *const own = place_name(all.all[index], FALSE);
			if (own && !lstrcmpiW(own, name))
				found = place_copy(all.all[index]);
			release_memory(own);
		}
		places_free(&all);
		return found;
	}
	if (!(folder = place_path(self)))
		return NULL;
	if ((path = joined(folder, L'\\', name)))
		found = place_named(path);
	release_memory(path);
	release_memory(folder);
	return found;
}

/* ---- what is known of it ---- */

DWORD place_attributes(const place *self)
{
	SFGAOF attributes = 0;
	if (!self->item)
		return SFGAO_CANCOPY | (self->folder ? SFGAO_FOLDER | SFGAO_BROWSABLE : SFGAO_STREAM);
	IShellItem_GetAttributes(self->item, SFGAO_FOLDER | SFGAO_LINK | SFGAO_FILESYSTEM | SFGAO_BROWSABLE | SFGAO_HIDDEN, &attributes);
	return attributes;
}

BOOL place_details(const place *self, WIN32_FILE_ATTRIBUTE_DATA *out)
{
	WCHAR *path;
	BOOL known;
	ZeroMemory(out, sizeof *out);
	if (!self->item) {
		/* The date an entry has in the archive is that of the archive to who only lists it. */
		known = GetFileAttributesExW(self->archive, GetFileExInfoStandard, out);
		out->dwFileAttributes = self->folder ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
		out->nFileSizeHigh = (DWORD)(self->size >> 32);
		out->nFileSizeLow = (DWORD)self->size;
		return known;
	}
	path = place_path(self);
	known = path && GetFileAttributesExW(path, GetFileExInfoStandard, out);
	release_memory(path);
	return known;
}

void place_kind(const place *self, WCHAR *out, UINT capacity)
{
	SHFILEINFOW info = {0};
	WCHAR *const path = place_path(self);
	if (path)
		SHGetFileInfoW(path, self->folder ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL, &info, sizeof info, SHGFI_TYPENAME | SHGFI_USEFILEATTRIBUTES);
	release_memory(path);
	lstrcpynW(out, info.szTypeName, (int)capacity);
}
