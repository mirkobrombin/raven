/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the system's monikers: what each is, how they compose, compare and are named. What they lead to is in
 * monikerbind.c. */
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <ole2.h>

#include "classes.h"
#include "moniker.h"

static const GUID system_classes[] = {
	[KIND_COMPOSITE] = {0x00000309, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}}, [KIND_FILE] = {0x00000303, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}},
	[KIND_ANTI] = {0x00000305, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}}, [KIND_ITEM] = {0x00000304, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}},
	[KIND_POINTER] = {0x00000306, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}}, [KIND_CLASS] = {0x0000031a, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}},
};
static const GUID new_class = {0xecabafc6, 0x7f19, 0x11d2, {0x97, 0x8e, 0, 0, 0xf8, 0x75, 0x7e, 0x2a}};

moniker *raven_moniker_of(IMoniker *iface)
{
	return iface && iface->lpVtbl == &raven_moniker_table ? (moniker *)iface : NULL;
}

static WCHAR *copy_of(const WCHAR *text)
{
	const SIZE_T size = (lstrlenW(text) + 1) * sizeof(WCHAR);
	WCHAR *copy = HeapAlloc(GetProcessHeap(), 0, size);
	if (copy)
		CopyMemory(copy, text, size);
	return copy;
}

HRESULT raven_new_moniker(moniker_kind kind, const WCHAR *delimiter, const WCHAR *text, REFCLSID clsid, IUnknown *object, IMoniker **out)
{
	moniker *self = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *self);
	*out = NULL;
	if (!self)
		return E_OUTOFMEMORY;
	self->iface.lpVtbl = (IMonikerVtbl *)&raven_moniker_table;
	self->refs = 1;
	self->kind = kind;
	self->delimiter = copy_of(delimiter ? delimiter : L"");
	self->text = copy_of(text ? text : L"");
	if (clsid)
		self->clsid = *clsid;
	self->object = object;
	if (object)
		IUnknown_AddRef(object);
	if (!self->delimiter || !self->text) {
		IMoniker_Release(&self->iface);
		return E_OUTOFMEMORY;
	}
	*out = &self->iface;
	return S_OK;
}

HRESULT raven_compose(IMoniker *const *parts, ULONG count, IMoniker **out)
{
	ULONG index;
	*out = count == 1 ? parts[0] : NULL;
	if (*out)
		IMoniker_AddRef(*out);
	if (count < 2)
		return S_OK;
	HRESULT result = raven_new_moniker(KIND_COMPOSITE, NULL, NULL, NULL, NULL, out);
	if (FAILED(result))
		return result;
	moniker *self = (moniker *)*out;
	self->parts = HeapAlloc(GetProcessHeap(), 0, count * sizeof *parts);
	if (!self->parts) {
		IMoniker_Release(*out);
		*out = NULL;
		return E_OUTOFMEMORY;
	}
	for (index = 0; index < count; ++index) {
		self->parts[index] = parts[index];
		IMoniker_AddRef(parts[index]);
	}
	self->count = count;
	return S_OK;
}

static HRESULT WINAPI moniker_QueryInterface(IMoniker *iface, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IPersist) || IsEqualIID(iid, &IID_IPersistStream) || IsEqualIID(iid, &IID_IMoniker) ? iface : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IMoniker_AddRef(iface);
	return S_OK;
}

static ULONG WINAPI moniker_AddRef(IMoniker *iface)
{
	return InterlockedIncrement(&((moniker *)iface)->refs);
}

static ULONG WINAPI moniker_Release(IMoniker *iface)
{
	moniker *self = (moniker *)iface;
	const LONG refs = InterlockedDecrement(&self->refs);
	if (refs)
		return refs;
	while (self->count) {
		--self->count;
		IMoniker_Release(self->parts[self->count]);
	}
	if (self->object)
		IUnknown_Release(self->object);
	HeapFree(GetProcessHeap(), 0, self->parts);
	HeapFree(GetProcessHeap(), 0, self->delimiter);
	HeapFree(GetProcessHeap(), 0, self->text);
	HeapFree(GetProcessHeap(), 0, self);
	return 0;
}

static HRESULT WINAPI moniker_GetClassID(IMoniker *iface, CLSID *out)
{
	const moniker *self = (moniker *)iface;
	if (!out)
		return E_POINTER;
	*out = self->kind == KIND_NEW ? new_class : system_classes[self->kind];
	return S_OK;
}

static HRESULT WINAPI moniker_IsDirty(IMoniker *iface)
{
	return S_FALSE;
}

static HRESULT WINAPI moniker_Load(IMoniker *iface, IStream *stream)
{
	return stream ? raven_moniker_load((moniker *)iface, stream) : E_INVALIDARG;
}

static HRESULT WINAPI moniker_Save(IMoniker *iface, IStream *stream, BOOL clear)
{
	return stream ? raven_moniker_save((moniker *)iface, stream) : E_INVALIDARG;
}

/* What saving writes, with room to spare: each part with its class, and its texts in both widths. */
static HRESULT WINAPI moniker_GetSizeMax(IMoniker *iface, ULARGE_INTEGER *out)
{
	const moniker *self = (moniker *)iface;
	ULARGE_INTEGER part;
	ULONG index;
	if (!out)
		return E_POINTER;
	out->QuadPart = 64 + (ULONGLONG)(lstrlenW(self->delimiter) + lstrlenW(self->text) + 2) * 4;
	for (index = 0; index < self->count; ++index)
		if (SUCCEEDED(IMoniker_GetSizeMax(self->parts[index], &part)))
			out->QuadPart += sizeof(CLSID) + part.QuadPart;
	return S_OK;
}

static HRESULT WINAPI moniker_BindToObject(IMoniker *iface, IBindCtx *context, IMoniker *left, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return context && iid ? raven_bind_object((moniker *)iface, context, left, iid, out) : E_INVALIDARG;
}

static HRESULT WINAPI moniker_BindToStorage(IMoniker *iface, IBindCtx *context, IMoniker *left, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return context && iid ? raven_bind_storage((moniker *)iface, context, left, iid, out) : E_INVALIDARG;
}

static HRESULT WINAPI moniker_Reduce(IMoniker *iface, IBindCtx *context, DWORD how, IMoniker **left, IMoniker **out)
{
	if (!out)
		return E_POINTER;
	*out = iface;
	IMoniker_AddRef(iface);
	return MK_S_REDUCED_TO_SELF;
}

/* --- Composition. --- */

static BOOL is_absolute(const WCHAR *path)
{
	return path[0] == '\\' || path[0] == '/' || (path[0] && path[1] == ':');
}

/* A relative path after another: each "..\" it starts with takes a folder, or the file, off the end of the first. */
static HRESULT join_paths(const moniker *first, const moniker *second, IMoniker **out)
{
	const WCHAR *rest = second->text;
	if (is_absolute(rest))
		return MK_E_SYNTAX;
	int length = lstrlenW(first->text);
	WCHAR *joined = HeapAlloc(GetProcessHeap(), 0, (length + lstrlenW(rest) + 2) * sizeof(WCHAR));
	if (!joined)
		return E_OUTOFMEMORY;
	lstrcpyW(joined, first->text);
	while (length && rest[0] == '.' && rest[1] == '.' && (rest[2] == '\\' || !rest[2])) {
		rest += rest[2] ? 3 : 2;
		while (length && joined[--length] != '\\')
			;
		joined[length] = 0;
	}
	if (length && joined[length - 1] != '\\' && *rest)
		lstrcatW(joined, L"\\");
	lstrcatW(joined, rest);
	const HRESULT result = raven_new_moniker(KIND_FILE, NULL, joined, NULL, NULL, out);
	HeapFree(GetProcessHeap(), 0, joined);
	return result;
}

static HRESULT WINAPI moniker_ComposeWith(IMoniker *iface, IMoniker *right, BOOL only_if_not_generic, IMoniker **out)
{
	const moniker *self = (moniker *)iface, *given = raven_moniker_of(right);
	DWORD system = MKSYS_NONE;
	if (!right || !out)
		return E_POINTER;
	*out = NULL;
	if (self->kind != KIND_COMPOSITE && self->kind != KIND_ANTI && IMoniker_IsSystemMoniker(right, &system) == S_OK && system == MKSYS_ANTIMONIKER)
		return S_OK;
	if (self->kind == KIND_FILE && given && given->kind == KIND_FILE)
		return join_paths(self, given, out);
	return only_if_not_generic ? MK_E_NEEDGENERIC : CreateGenericComposite(iface, right, out);
}

/* The parts of a moniker, each with a reference; a foreign composite counts as one part. */
static ULONG add_parts(IMoniker **row, IMoniker *item)
{
	const moniker *known = raven_moniker_of(item);
	ULONG index;
	if (!known || known->kind != KIND_COMPOSITE) {
		row[0] = item;
		IMoniker_AddRef(item);
		return 1;
	}
	for (index = 0; index < known->count; ++index) {
		row[index] = known->parts[index];
		IMoniker_AddRef(row[index]);
	}
	return known->count;
}

static ULONG parts_of(IMoniker *item)
{
	const moniker *known = raven_moniker_of(item);
	return known && known->kind == KIND_COMPOSITE ? known->count : item ? 1 : 0;
}

/* The two in a row, where those that meet may cancel each other or become one, which then meets the next. */
HRESULT WINAPI CreateGenericComposite(LPMONIKER first, LPMONIKER rest, LPMONIKER *out)
{
	IMoniker **row, *merged;
	ULONG left, right, total, index;
	HRESULT result = S_OK;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!first || !rest)
		return !first && !rest ? S_OK : raven_compose(first ? &first : &rest, 1, out);
	total = parts_of(first) + parts_of(rest);
	row = HeapAlloc(GetProcessHeap(), 0, total * sizeof *row);
	if (!row)
		return E_OUTOFMEMORY;
	left = add_parts(row, first);
	add_parts(row + left, rest);
	for (right = left; left && right < total;) {
		result = IMoniker_ComposeWith(row[left - 1], row[right], TRUE, &merged);
		if (FAILED(result))
			break;
		IMoniker_Release(row[left - 1]);
		IMoniker_Release(row[right]);
		++right;
		if (merged) {
			row[left - 1] = merged;
			break;
		}
		--left;
	}
	/* Two that need a composite make one; paths that cannot follow each other make none. */
	result = result == MK_E_NEEDGENERIC || SUCCEEDED(result) ? S_OK : result;
	for (; right < total; ++right)
		row[left++] = row[right];
	if (SUCCEEDED(result))
		result = raven_compose(row, left, out);
	for (index = 0; index < left; ++index)
		IMoniker_Release(row[index]);
	HeapFree(GetProcessHeap(), 0, row);
	return result;
}

static HRESULT WINAPI moniker_Enum(IMoniker *iface, BOOL forward, IEnumMoniker **out)
{
	const moniker *self = (moniker *)iface;
	IMoniker **row;
	ULONG index;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (self->kind != KIND_COMPOSITE)
		return S_OK;
	row = HeapAlloc(GetProcessHeap(), 0, self->count * sizeof *row);
	if (!row)
		return E_OUTOFMEMORY;
	for (index = 0; index < self->count; ++index)
		row[index] = self->parts[forward ? index : self->count - 1 - index];
	const HRESULT result = raven_list_monikers(row, self->count, 0, out);
	HeapFree(GetProcessHeap(), 0, row);
	return result;
}

/* --- Comparison. --- */

static HRESULT WINAPI moniker_IsEqual(IMoniker *iface, IMoniker *other)
{
	const moniker *self = (moniker *)iface, *given = raven_moniker_of(other);
	ULONG index;
	if (!other)
		return E_INVALIDARG;
	if (!given || given->kind != self->kind || given->count != self->count)
		return S_FALSE;
	for (index = 0; index < self->count; ++index)
		if (IMoniker_IsEqual(self->parts[index], given->parts[index]) != S_OK)
			return S_FALSE;
	return !lstrcmpiW(self->delimiter, given->delimiter) && !lstrcmpiW(self->text, given->text) && IsEqualCLSID(&self->clsid, &given->clsid) &&
		self->object == given->object ? S_OK : S_FALSE;
}

static HRESULT WINAPI moniker_Hash(IMoniker *iface, DWORD *out)
{
	const moniker *self = (moniker *)iface;
	const WCHAR *at;
	ULONG index;
	DWORD part;
	if (!out)
		return E_POINTER;
	DWORD hash = self->clsid.Data1 ^ (DWORD)(ULONG_PTR)self->object ^ (self->kind == KIND_ANTI ? 0x80000001 : 0);
	for (at = self->text; *at; ++at)
		hash = hash * 31 + (DWORD)(ULONG_PTR)CharUpperW((WCHAR *)(ULONG_PTR)*at);
	for (index = 0; index < self->count; ++index)
		if (SUCCEEDED(IMoniker_Hash(self->parts[index], &part)))
			hash = hash * 31 + part;
	*out = hash;
	return S_OK;
}

static HRESULT WINAPI moniker_IsRunning(IMoniker *iface, IBindCtx *context, IMoniker *left, IMoniker *newly)
{
	return raven_moniker_running((moniker *)iface, context, left, newly);
}

static HRESULT WINAPI moniker_GetTimeOfLastChange(IMoniker *iface, IBindCtx *context, IMoniker *left, FILETIME *out)
{
	return out ? raven_moniker_changed((moniker *)iface, context, left, out) : E_POINTER;
}

/* What cancels a moniker: an anti-moniker for each part. */
static HRESULT WINAPI moniker_Inverse(IMoniker *iface, IMoniker **out)
{
	const moniker *self = (moniker *)iface;
	IMoniker *anti, **row;
	ULONG index;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (self->kind == KIND_ANTI)
		return MK_E_NOINVERSE;
	HRESULT result = CreateAntiMoniker(&anti);
	if (FAILED(result) || self->kind != KIND_COMPOSITE) {
		*out = anti;
		return result;
	}
	row = HeapAlloc(GetProcessHeap(), 0, self->count * sizeof *row);
	for (index = 0; row && index < self->count; ++index)
		row[index] = anti;
	result = row ? raven_compose(row, self->count, out) : E_OUTOFMEMORY;
	HeapFree(GetProcessHeap(), 0, row);
	IMoniker_Release(anti);
	return result;
}

/* How many characters two paths share, whole names only. */
static int shared_path(const WCHAR *left, const WCHAR *right)
{
	int at = 0, end = 0;
	WCHAR pair[2][2] = {{0}};
	for (;; ++at) {
		const BOOL left_ends = !left[at] || left[at] == '\\', right_ends = !right[at] || right[at] == '\\';
		if (left_ends && right_ends)
			end = at;
		if (!left[at] || !right[at])
			return end;
		pair[0][0] = left[at];
		pair[1][0] = right[at];
		if (lstrcmpiW(pair[0], pair[1]))
			return end;
	}
}

static HRESULT shared_folder(const moniker *self, const moniker *given, IMoniker **out)
{
	const int shared = shared_path(self->text, given->text);
	if (!shared)
		return MK_E_NOPREFIX;
	if (shared == lstrlenW(self->text) || shared == lstrlenW(given->text)) {
		const BOOL mine = shared == lstrlenW(self->text);
		*out = (IMoniker *)(mine ? &self->iface : &given->iface);
		IMoniker_AddRef(*out);
		return mine ? shared == lstrlenW(given->text) ? MK_S_US : MK_S_ME : MK_S_HIM;
	}
	WCHAR *folder = copy_of(self->text);
	if (!folder)
		return E_OUTOFMEMORY;
	folder[shared == 2 && folder[1] == ':' ? 3 : shared] = 0;
	const HRESULT result = raven_new_moniker(KIND_FILE, NULL, folder, NULL, NULL, out);
	HeapFree(GetProcessHeap(), 0, folder);
	return result;
}

HRESULT WINAPI MonikerCommonPrefixWith(LPMONIKER first, LPMONIKER second, LPMONIKER *out)
{
	IMoniker **left, **right, *folder = NULL;
	ULONG left_count, right_count, shared = 0, index;
	HRESULT result;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!first || !second)
		return E_INVALIDARG;
	left_count = parts_of(first);
	right_count = parts_of(second);
	left = HeapAlloc(GetProcessHeap(), 0, (left_count + right_count) * sizeof *left);
	if (!left)
		return E_OUTOFMEMORY;
	right = left + left_count;
	add_parts(left, first);
	add_parts(right, second);
	while (shared < left_count && shared < right_count && IMoniker_IsEqual(left[shared], right[shared]) == S_OK)
		++shared;
	const moniker *mine = shared < left_count ? raven_moniker_of(left[shared]) : NULL, *other = shared < right_count ? raven_moniker_of(right[shared]) : NULL;
	if (!shared && mine && other && mine->kind == KIND_FILE && other->kind == KIND_FILE) {
		/* Paths that start alike share a folder; it is the whole of a side only when that side is one path. */
		result = shared_folder(mine, other, &folder);
		if (SUCCEEDED(result)) {
			*out = folder;
			if ((result == MK_S_ME && left_count > 1) || (result == MK_S_HIM && right_count > 1))
				result = S_OK;
		}
	} else if (!shared) {
		result = MK_E_NOPREFIX;
	} else {
		result = raven_compose(left, shared, out);
		if (SUCCEEDED(result))
			result = shared == left_count ? shared == right_count ? MK_S_US : MK_S_ME : shared == right_count ? MK_S_HIM : S_OK;
	}
	for (index = 0; index < left_count + right_count; ++index)
		IMoniker_Release(left[index]);
	HeapFree(GetProcessHeap(), 0, left);
	return result;
}

static HRESULT WINAPI moniker_CommonPrefixWith(IMoniker *iface, IMoniker *other, IMoniker **out)
{
	return MonikerCommonPrefixWith(iface, other, out);
}

/* The way from one path to another: up from the first to the folder they share, then down. */
static HRESULT relative_path(const moniker *self, const moniker *other, IMoniker **out)
{
	const int shared = shared_path(self->text, other->text);
	const WCHAR *at, *rest = other->text + shared;
	int levels = 0;
	if (!shared) {
		*out = (IMoniker *)&other->iface;
		IMoniker_AddRef(*out);
		return MK_S_HIM;
	}
	for (at = self->text + shared; *at; ++at)
		levels += *at == '\\' && at[1];
	WCHAR *path = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (levels * 3 + lstrlenW(rest) + 1) * sizeof(WCHAR));
	if (!path)
		return E_OUTOFMEMORY;
	while (levels--)
		lstrcatW(path, L"..\\");
	lstrcatW(path, *rest == '\\' ? rest + 1 : rest);
	const HRESULT result = raven_new_moniker(KIND_FILE, NULL, path, NULL, NULL, out);
	HeapFree(GetProcessHeap(), 0, path);
	return result;
}

HRESULT WINAPI MonikerRelativePathTo(LPMONIKER from, LPMONIKER to, LPMONIKER *out, WINBOOL reserved)
{
	IMoniker **left, **right, *up = NULL, *down = NULL, *anti = NULL;
	ULONG left_count, right_count, shared = 0, index;
	HRESULT result;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!from || !to)
		return E_INVALIDARG;
	const moniker *self = raven_moniker_of(from), *other = raven_moniker_of(to);
	if (self && other && self->kind == KIND_FILE && other->kind == KIND_FILE)
		return relative_path(self, other, out);
	left_count = parts_of(from);
	right_count = parts_of(to);
	left = HeapAlloc(GetProcessHeap(), 0, (left_count + right_count) * sizeof *left);
	if (!left)
		return E_OUTOFMEMORY;
	right = left + left_count;
	add_parts(left, from);
	add_parts(right, to);
	while (shared < left_count && shared < right_count && IMoniker_IsEqual(left[shared], right[shared]) == S_OK)
		++shared;
	if (!shared) {
		*out = to;
		IMoniker_AddRef(to);
		result = MK_S_HIM;
	} else {
		result = raven_compose(right + shared, right_count - shared, &down);
		for (index = shared; SUCCEEDED(result) && index < left_count; ++index) {
			IMoniker *longer = NULL;
			result = CreateAntiMoniker(&anti);
			if (SUCCEEDED(result)) {
				result = CreateGenericComposite(anti, up, &longer);
				IMoniker_Release(anti);
			}
			if (up)
				IMoniker_Release(up);
			up = longer;
		}
		if (SUCCEEDED(result))
			result = CreateGenericComposite(up, down, out);
		if (up)
			IMoniker_Release(up);
		if (down)
			IMoniker_Release(down);
	}
	for (index = 0; index < left_count + right_count; ++index)
		IMoniker_Release(left[index]);
	HeapFree(GetProcessHeap(), 0, left);
	return result;
}

static HRESULT WINAPI moniker_RelativePathTo(IMoniker *iface, IMoniker *other, IMoniker **out)
{
	return MonikerRelativePathTo(iface, other, out, TRUE);
}

/* --- Names. --- */

static HRESULT composite_name(const moniker *self, IBindCtx *context, LPOLESTR *out)
{
	LPOLESTR name = NULL, part, longer;
	ULONG index;
	for (index = 0; index < self->count; ++index) {
		const HRESULT result = IMoniker_GetDisplayName(self->parts[index], context, NULL, &part);
		longer = SUCCEEDED(result) ? CoTaskMemRealloc(name, ((name ? lstrlenW(name) : 0) + lstrlenW(part) + 1) * sizeof(WCHAR)) : NULL;
		if (!longer) {
			CoTaskMemFree(name);
			if (SUCCEEDED(result))
				CoTaskMemFree(part);
			return SUCCEEDED(result) ? E_OUTOFMEMORY : result;
		}
		if (!name)
			longer[0] = 0;
		name = longer;
		lstrcatW(name, part);
		CoTaskMemFree(part);
	}
	*out = name;
	return S_OK;
}

static HRESULT WINAPI moniker_GetDisplayName(IMoniker *iface, IBindCtx *context, IMoniker *left, LPOLESTR *out)
{
	const moniker *self = (moniker *)iface;
	WCHAR name[64];
	if (!out)
		return E_POINTER;
	*out = NULL;
	switch (self->kind) {
	case KIND_COMPOSITE:
		return composite_name(self, context, out);
	case KIND_ANTI:
		return raven_task_text(L"\\..", out);
	case KIND_CLASS:
	case KIND_NEW:
		/* "clsid:" is followed by the class without its braces and always ends with a colon; "new:" keeps the braces, and the colon
		 * only follows what stands after the class. */
		lstrcpyW(name, self->kind == KIND_CLASS ? L"clsid:" : L"new:");
		StringFromGUID2(&self->clsid, name + lstrlenW(name), 40);
		if (self->kind == KIND_CLASS) {
			MoveMemory(name + 6, name + 7, 36 * sizeof(WCHAR));
			name[42] = 0;
		}
		*out = CoTaskMemAlloc((lstrlenW(name) + lstrlenW(self->text) + 2) * sizeof(WCHAR));
		if (!*out)
			return E_OUTOFMEMORY;
		lstrcpyW(*out, name);
		lstrcatW(*out, self->text);
		if (self->kind == KIND_CLASS || *self->text)
			lstrcatW(*out, L":");
		return S_OK;
	case KIND_POINTER:
		return E_NOTIMPL;
	default:
		*out = CoTaskMemAlloc((lstrlenW(self->delimiter) + lstrlenW(self->text) + 1) * sizeof(WCHAR));
		if (!*out)
			return E_OUTOFMEMORY;
		lstrcpyW(*out, self->delimiter);
		lstrcatW(*out, self->text);
		return S_OK;
	}
}

static HRESULT WINAPI moniker_ParseDisplayName(IMoniker *iface, IBindCtx *context, IMoniker *left, LPOLESTR name, ULONG *eaten, IMoniker **out)
{
	if (!out || !eaten)
		return E_POINTER;
	*out = NULL;
	*eaten = 0;
	return context && name ? raven_moniker_parse((moniker *)iface, context, left, name, eaten, out) : E_INVALIDARG;
}

static HRESULT WINAPI moniker_IsSystemMoniker(IMoniker *iface, DWORD *out)
{
	const moniker *self = (moniker *)iface;
	if (!out)
		return E_POINTER;
	*out = self->kind == KIND_NEW ? MKSYS_NONE : (DWORD)self->kind;
	return self->kind == KIND_NEW ? S_FALSE : S_OK;
}

const IMonikerVtbl raven_moniker_table = {moniker_QueryInterface, moniker_AddRef, moniker_Release, moniker_GetClassID, moniker_IsDirty, moniker_Load, moniker_Save,
	moniker_GetSizeMax, moniker_BindToObject, moniker_BindToStorage, moniker_Reduce, moniker_ComposeWith, moniker_Enum, moniker_IsEqual, moniker_Hash,
	moniker_IsRunning, moniker_GetTimeOfLastChange, moniker_Inverse, moniker_CommonPrefixWith, moniker_RelativePathTo, moniker_GetDisplayName,
	moniker_ParseDisplayName, moniker_IsSystemMoniker};

/* --- The calls that make them. --- */

HRESULT WINAPI CreateFileMoniker(LPCOLESTR path, IMoniker **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return path ? raven_new_moniker(KIND_FILE, NULL, path, NULL, NULL, out) : MK_E_SYNTAX;
}

HRESULT WINAPI CreateItemMoniker(LPCOLESTR delimiter, LPCOLESTR item, IMoniker **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	return item ? raven_new_moniker(KIND_ITEM, delimiter, item, NULL, NULL, out) : MK_E_SYNTAX;
}

HRESULT WINAPI CreateAntiMoniker(LPMONIKER *out)
{
	return out ? raven_new_moniker(KIND_ANTI, NULL, NULL, NULL, NULL, out) : E_POINTER;
}

HRESULT WINAPI CreatePointerMoniker(LPUNKNOWN object, LPMONIKER *out)
{
	return out ? raven_new_moniker(KIND_POINTER, NULL, NULL, NULL, object, out) : E_POINTER;
}

HRESULT WINAPI CreateClassMoniker(REFCLSID clsid, LPMONIKER *out)
{
	return out && clsid ? raven_new_moniker(KIND_CLASS, NULL, NULL, clsid, NULL, out) : E_POINTER;
}

/* Which moniker a class is of; 0 for any other class. */
static moniker_kind kind_of(REFCLSID clsid)
{
	static const moniker_kind kinds[] = {KIND_COMPOSITE, KIND_FILE, KIND_ANTI, KIND_ITEM, KIND_POINTER, KIND_CLASS};
	ULONG index;
	for (index = 0; index < ARRAYSIZE(kinds); ++index)
		if (IsEqualCLSID(clsid, &system_classes[kinds[index]]))
			return kinds[index];
	return IsEqualCLSID(clsid, &new_class) ? KIND_NEW : 0;
}

BOOL raven_moniker_class(REFCLSID clsid)
{
	return kind_of(clsid) != 0;
}

/* An empty moniker of a class, which a stream then fills. */
HRESULT raven_make_moniker(REFCLSID clsid, REFIID iid, void **out)
{
	IMoniker *made;
	HRESULT result = raven_new_moniker(kind_of(clsid), NULL, NULL, NULL, NULL, &made);
	if (FAILED(result))
		return result;
	result = IMoniker_QueryInterface(made, iid, out);
	IMoniker_Release(made);
	return result;
}
