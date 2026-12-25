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
