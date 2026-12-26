/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: arrays of shell items and their enumerators, and what a shell item binds to. */
#include "items.h"
#include <shlguid.h>

/* The items an array and its enumerators share. */
typedef struct {
	IShellItemArray face;
	LONG references;
	DWORD count;
	IShellItem *items[];
} item_array;

typedef struct {
	IEnumShellItems face;
	LONG references;
	item_array *array;
	DWORD next;
} item_enum;

static HRESULT WINAPI walk_query(IEnumShellItems *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IEnumShellItems) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IEnumShellItems_AddRef(face);
	return S_OK;
}

static ULONG WINAPI walk_reference(IEnumShellItems *face) { return InterlockedIncrement(&((item_enum *)face)->references); }

static ULONG WINAPI walk_release(IEnumShellItems *face)
{
	item_enum *self = (item_enum *)face;
	const LONG left = InterlockedDecrement(&self->references);
	if (!left) {
		IShellItemArray_Release(&self->array->face);
		HeapFree(GetProcessHeap(), 0, self);
	}
	return left;
}

static HRESULT WINAPI walk_next(IEnumShellItems *face, ULONG wanted, IShellItem **out, ULONG *fetched)
{
	item_enum *self = (item_enum *)face;
	ULONG given = 0;
	if (!out || (wanted > 1 && !fetched))
		return E_INVALIDARG;
	for (; given < wanted && self->next < self->array->count; ++given) {
		out[given] = self->array->items[self->next++];
		IShellItem_AddRef(out[given]);
	}
	if (fetched)
		*fetched = given;
	return given == wanted ? S_OK : S_FALSE;
}

static HRESULT WINAPI walk_skip(IEnumShellItems *face, ULONG count)
{
	item_enum *self = (item_enum *)face;
	const DWORD left = self->array->count - self->next;
	self->next += count < left ? count : left;
	return count <= left ? S_OK : S_FALSE;
}

static HRESULT WINAPI walk_reset(IEnumShellItems *face)
{
	((item_enum *)face)->next = 0;
	return S_OK;
}

static HRESULT make_walk(item_array *array, DWORD next, IEnumShellItems **out);

static HRESULT WINAPI walk_clone(IEnumShellItems *face, IEnumShellItems **out)
{
	return make_walk(((item_enum *)face)->array, ((item_enum *)face)->next, out);
}

static const IEnumShellItemsVtbl walk_table = {walk_query, walk_reference, walk_release, walk_next, walk_skip, walk_reset, walk_clone};

static HRESULT make_walk(item_array *array, DWORD next, IEnumShellItems **out)
{
	item_enum *self;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!(self = HeapAlloc(GetProcessHeap(), 0, sizeof *self)))
		return E_OUTOFMEMORY;
	self->face.lpVtbl = (IEnumShellItemsVtbl *)&walk_table;
	self->references = 1;
	self->array = array;
	self->next = next;
	IShellItemArray_AddRef(&array->face);
	*out = &self->face;
	return S_OK;
}

static HRESULT WINAPI array_query(IShellItemArray *face, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IShellItemArray) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IShellItemArray_AddRef(face);
	return S_OK;
}

static ULONG WINAPI array_reference(IShellItemArray *face) { return InterlockedIncrement(&((item_array *)face)->references); }

static ULONG WINAPI array_release(IShellItemArray *face)
{
	item_array *self = (item_array *)face;
	const LONG left = InterlockedDecrement(&self->references);
	if (!left) {
		for (DWORD index = 0; index < self->count; ++index)
			IShellItem_Release(self->items[index]);
		HeapFree(GetProcessHeap(), 0, self);
	}
	return left;
}

/* Many items bind together only to a data object that names them all. */
static HRESULT WINAPI array_bind(IShellItemArray *face, IBindCtx *context, REFGUID handler, REFIID iid, void **out)
{
	item_array *self = (item_array *)face;
	PathList paths = {NULL};
	WCHAR path[MAX_PATH];
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (IsEqualGUID(handler, &BHID_EnumItems)) {
		IEnumShellItems *walk;
		HRESULT result = make_walk(self, 0, &walk);
		if (SUCCEEDED(result)) {
			result = IEnumShellItems_QueryInterface(walk, iid, out);
			IEnumShellItems_Release(walk);
		}
		return result;
	}
	if (!IsEqualGUID(handler, &BHID_DataObject))
		return MK_E_NOOBJECT;
	for (DWORD index = 0; index < self->count; ++index)
		if (FAILED(raven_item_path(self->items[index], path)) || !raven_add_path(&paths, path)) {
			HeapFree(GetProcessHeap(), 0, paths.text);
			return E_OUTOFMEMORY;
		}
	return raven_files_object(&paths, NULL, iid, out);
}

static HRESULT WINAPI array_store(IShellItemArray *face, GETPROPERTYSTOREFLAGS flags, REFIID iid, void **out)
{
	*out = NULL;
	return E_NOTIMPL;
}

static HRESULT WINAPI array_descriptions(IShellItemArray *face, REFPROPERTYKEY key, REFIID iid, void **out)
{
	*out = NULL;
	return E_NOTIMPL;
}

/* The attributes all the items have, or those any has; S_FALSE when they are not all that were asked for. */
static HRESULT WINAPI array_attributes(IShellItemArray *face, SIATTRIBFLAGS flags, SFGAOF mask, SFGAOF *out)
{
	item_array *self = (item_array *)face;
	const BOOL any = (flags & SIATTRIBFLAGS_MASK) == SIATTRIBFLAGS_OR;
	SFGAOF all = any ? 0 : mask, found;
	if (!out)
		return E_POINTER;
	for (DWORD index = 0; index < self->count; ++index) {
		found = 0;
		IShellItem_GetAttributes(self->items[index], mask, &found);
		all = any ? all | found : all & found;
	}
	*out = all & mask;
	return *out == mask ? S_OK : S_FALSE;
}

static HRESULT WINAPI array_count(IShellItemArray *face, DWORD *count)
{
	*count = ((item_array *)face)->count;
	return S_OK;
}

static HRESULT WINAPI array_at(IShellItemArray *face, DWORD index, IShellItem **out)
{
	item_array *self = (item_array *)face;
	*out = index < self->count ? self->items[index] : NULL;
	if (!*out)
		return E_INVALIDARG;
	IShellItem_AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI array_enumerate(IShellItemArray *face, IEnumShellItems **out) { return make_walk((item_array *)face, 0, out); }

static const IShellItemArrayVtbl array_table = {array_query, array_reference, array_release, array_bind, array_store, array_descriptions, array_attributes, array_count, array_at, array_enumerate};

HRESULT raven_item_array(IShellItem *const *items, DWORD count, REFIID iid, void **out)
{
	item_array *self = HeapAlloc(GetProcessHeap(), 0, sizeof *self + count * sizeof *items);
	HRESULT result;
	*out = NULL;
	if (!self)
		return E_OUTOFMEMORY;
	self->face.lpVtbl = (IShellItemArrayVtbl *)&array_table;
	self->references = 1;
	self->count = count;
	for (DWORD index = 0; index < count; ++index) {
		self->items[index] = items[index];
		IShellItem_AddRef(items[index]);
	}
	result = IShellItemArray_QueryInterface(&self->face, iid, out);
	IShellItemArray_Release(&self->face);
	return result;
}

/* The items made so far, given to an array and let go. */
static HRESULT finish_array(IShellItem **items, DWORD count, HRESULT result, REFIID iid, void **out)
{
	if (SUCCEEDED(result))
		result = raven_item_array(items, count, iid, out);
	/* The calls of an interface name their object twice. */
	while (count) {
		--count;
		IShellItem_Release(items[count]);
	}
	HeapFree(GetProcessHeap(), 0, items);
	return result;
}

/* What a folder holds, as an enumerator of items. */
static HRESULT enumerate_folder(const WCHAR *path, REFIID iid, void **out)
{
	WCHAR name[MAX_PATH];
	WIN32_FIND_DATAW found;
	IShellItem **items = NULL, **more;
	IShellItemArray *array;
	DWORD count = 0, room = 0;
	HRESULT result = S_OK;
	HANDLE search;
	join_path(name, MAX_PATH, path, L"*");
	search = FindFirstFileW(name, &found);
	if (search != INVALID_HANDLE_VALUE) {
		do {
			if (!lstrcmpW(found.cFileName, L".") || !lstrcmpW(found.cFileName, L"..") || found.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN)
				continue;
			if (count == room) {
				room = room ? 2 * room : 32;
				more = items ? HeapReAlloc(GetProcessHeap(), 0, items, room * sizeof *items) : HeapAlloc(GetProcessHeap(), 0, room * sizeof *items);
				if (!more) {
					result = E_OUTOFMEMORY;
					break;
				}
				items = more;
			}
			join_path(name, MAX_PATH, path, found.cFileName);
			if (SUCCEEDED(raven_item_from_path(name, &IID_IShellItem, (void **)&items[count])))
				++count;
		} while (FindNextFileW(search, &found));
		FindClose(search);
	}
	result = finish_array(items, count, result, &IID_IShellItemArray, (void **)&array);
	if (FAILED(result))
		return result;
	result = IShellItemArray_BindToHandler(array, NULL, &BHID_EnumItems, iid, out);
	IShellItemArray_Release(array);
	return result;
}

HRESULT raven_bind_item(const WCHAR *path, REFGUID handler, REFIID iid, void **out)
{
	PathList paths = {NULL};
	IStream *stream;
	HRESULT result;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (IsEqualGUID(handler, &BHID_SFObject))
		return GetFileAttributesW(path) & FILE_ATTRIBUTE_DIRECTORY ? raven_folder(path, iid, out) : E_NOINTERFACE;
	if (IsEqualGUID(handler, &BHID_EnumItems) || IsEqualGUID(handler, &BHID_StorageEnum))
		return enumerate_folder(path, iid, out);
	if (IsEqualGUID(handler, &BHID_DataObject) || (IsEqualGUID(handler, &BHID_SFUIObject) && IsEqualIID(iid, &IID_IDataObject)))
		return raven_add_path(&paths, path) ? raven_files_object(&paths, NULL, iid, out) : E_OUTOFMEMORY;
	/* The menu, the icon and the class of an item are its folder's to give. */
	if (IsEqualGUID(handler, &BHID_SFUIObject) || IsEqualGUID(handler, &BHID_AssociationArray)) {
		const PIDLIST_ABSOLUTE list = SHSimpleIDListFromPath(path);
		IShellFolder *folder;
		if (!list)
			return E_OUTOFMEMORY;
		result = raven_folder(L"", &IID_IShellFolder, (void **)&folder);
		if (SUCCEEDED(result)) {
			PCUITEMID_CHILD item = (PCUITEMID_CHILD)list;
			result = IShellFolder_GetUIObjectOf(folder, NULL, 1, &item, iid, NULL, out);
			IShellFolder_Release(folder);
		}
		ILFree(list);
		return result;
	}
	if (!IsEqualGUID(handler, &BHID_Stream))
		return MK_E_NOOBJECT;
	result = SHCreateStreamOnFileEx(path, STGM_READ | STGM_SHARE_DENY_NONE, 0, FALSE, NULL, &stream);
	if (SUCCEEDED(result)) {
		result = IStream_QueryInterface(stream, iid, out);
		IStream_Release(stream);
	}
	return result;
}

HRESULT WINAPI SHCreateShellItemArray(PCIDLIST_ABSOLUTE parent, IShellFolder *folder, UINT count, PCUITEMID_CHILD_ARRAY children, IShellItemArray **out)
{
	IShellItem **items;
	HRESULT result = S_OK;
	UINT made = 0;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if ((!parent && !folder) || !count || !children)
		return E_INVALIDARG;
	if (!(items = HeapAlloc(GetProcessHeap(), 0, count * sizeof *items)))
		return E_OUTOFMEMORY;
	while (made < count && SUCCEEDED(result = SHCreateItemWithParent(parent, folder, children[made], &IID_IShellItem, (void **)&items[made])))
		++made;
	return finish_array(items, made, result, &IID_IShellItemArray, (void **)out);
}

HRESULT WINAPI SHCreateShellItemArrayFromIDLists(UINT count, PCIDLIST_ABSOLUTE_ARRAY lists, IShellItemArray **out)
{
	IShellItem **items;
	HRESULT result = S_OK;
	UINT made = 0;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!count || !lists)
		return E_INVALIDARG;
	if (!(items = HeapAlloc(GetProcessHeap(), 0, count * sizeof *items)))
		return E_OUTOFMEMORY;
	while (made < count && SUCCEEDED(result = SHCreateItemWithParent(NULL, NULL, (PCUITEMID_CHILD)lists[made], &IID_IShellItem, (void **)&items[made])))
		++made;
	return finish_array(items, made, result, &IID_IShellItemArray, (void **)out);
}

HRESULT WINAPI SHCreateShellItemArrayFromShellItem(IShellItem *item, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return item ? raven_item_array(&item, 1, iid, out) : E_INVALIDARG;
}

/* The files a data object carries, as a drop or a paste gives them. */
HRESULT WINAPI SHCreateShellItemArrayFromDataObject(IDataObject *object, REFIID iid, void **out)
{
	FORMATETC format = {CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
	STGMEDIUM medium;
	WCHAR path[MAX_PATH];
	IShellItem **items;
	HRESULT result;
	UINT count, made = 0;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!object)
		return E_INVALIDARG;
	result = IDataObject_GetData(object, &format, &medium);
	if (FAILED(result))
		return result;
	count = DragQueryFileW(medium.hGlobal, 0xffffffff, NULL, 0);
	items = HeapAlloc(GetProcessHeap(), 0, (count + 1) * sizeof *items);
	result = !items ? E_OUTOFMEMORY : count ? S_OK : E_FAIL;
	for (; made < count && SUCCEEDED(result); made += SUCCEEDED(result))
		result = DragQueryFileW(medium.hGlobal, made, path, MAX_PATH) ? raven_item_from_path(path, &IID_IShellItem, (void **)&items[made]) : E_FAIL;
	ReleaseStgMedium(&medium);
	return items ? finish_array(items, made, result, iid, out) : result;
}
