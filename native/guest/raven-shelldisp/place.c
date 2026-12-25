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
