/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What every face does: its IUnknown and IInspectable, making one, and moving an object from one side to the other. */
#include "face.h"
#include <inspectable.h>
#include <winstring.h>

static const GUID iid_unknown = {0x00000000, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID iid_inspectable = {0xaf86e2e0, 0xb12d, 0x4c6a, {0x9c, 0x5a, 0xd7, 0xaa, 0x65, 0x10, 0x1e, 0x90}};

static int compare_guid(const GUID *left, const GUID *right)
{
	return memcmp(left, right, sizeof(GUID));
}

const struct face_kind *face_kind_of(REFIID iid)
{
	unsigned low = 0, high = face_kind_count;
	while (low < high) {
		const unsigned middle = (low + high) / 2;
		const int order = compare_guid(iid, face_kinds[middle].iid);
		if (!order)
			return &face_kinds[middle];
		if (order < 0)
			high = middle;
		else
			low = middle + 1;
	}
	return NULL;
}

static void *query(void *object, const GUID *iid)
{
	void *found = NULL;
	return SUCCEEDED(IUnknown_QueryInterface((IUnknown *)object, iid, &found)) ? found : NULL;
}

void face_release(void *object)
{
	if (object)
		IUnknown_Release((IUnknown *)object);
}

HRESULT face_make(IUnknown *object, REFIID iid, BOOL windows, void **out)
{
	const struct face_kind *kind = face_kind_of(iid);
	*out = NULL;
	if (!object || !kind || (windows && !kind->windows))
		return E_NOINTERFACE;
	void *witness = query(object, kind->targets[0]);
	if (!witness)
		return E_NOINTERFACE;
	struct face *self = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *self + kind->target_count * sizeof(void *));
	if (!self) {
		face_release(witness);
		return E_OUTOFMEMORY;
	}
	self->table = kind->table;
	self->refs = 1;
	self->kind = kind;
	self->owner = query(object, &iid_unknown);
	self->targets[0] = witness;
	for (unsigned index = 1; index < kind->target_count; ++index)
		self->targets[index] = query(object, kind->targets[index]);
	*out = self;
	return S_OK;
}

/* Lifetime: a face holds its owner and its targets, and drops them all with its last reference. */
ULONG STDMETHODCALLTYPE face_add(struct face *self)
{
	return (ULONG)InterlockedIncrement(&self->refs);
}

ULONG STDMETHODCALLTYPE face_drop(struct face *self)
{
	const LONG left = InterlockedDecrement(&self->refs);
	if (!left) {
		for (unsigned index = 0; index < self->kind->target_count; ++index)
			face_release(self->targets[index]);
		face_release(self->owner);
		HeapFree(GetProcessHeap(), 0, self);
	}
	return (ULONG)left;
}

HRESULT STDMETHODCALLTYPE face_query(struct face *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (!compare_guid(iid, self->kind->iid)) {
		face_add(self);
		*out = self;
		return S_OK;
	}
	const HRESULT result = IUnknown_QueryInterface(self->owner, iid, out);
	return result == E_NOINTERFACE ? face_make(self->owner, iid, FALSE, out) : result;
}

HRESULT STDMETHODCALLTYPE face_iids(struct face *self, ULONG *count, GUID **iids)
{
	IInspectable *owner = query(self->owner, &iid_inspectable);
	if (!owner)
		return E_NOTIMPL;
	const HRESULT result = IInspectable_GetIids(owner, count, iids);
	IInspectable_Release(owner);
	return result;
}

/* A Windows.UI.Xaml face names the owner's class in Windows.UI.Xaml when microsoft-ui-xaml names it in Microsoft.UI.Xaml. */
HRESULT STDMETHODCALLTYPE face_class_name(struct face *self, HSTRING *name)
{
	static const WCHAR microsoft[] = L"Microsoft.UI.Xaml", windows[] = L"Windows.UI.Xaml";
	IInspectable *owner = query(self->owner, &iid_inspectable);
	if (!name)
		return E_POINTER;
	*name = NULL;
	if (!owner)
		return E_NOTIMPL;
	HSTRING found = NULL;
	HRESULT result = IInspectable_GetRuntimeClassName(owner, &found);
	IInspectable_Release(owner);
	UINT32 length = 0;
	const WCHAR *text = WindowsGetStringRawBuffer(found, &length);
	const UINT32 prefix = ARRAYSIZE(microsoft) - 1;
	if (SUCCEEDED(result) && self->kind->windows && length >= prefix && !memcmp(text, microsoft, prefix * sizeof(WCHAR)) &&
		(length == prefix || text[prefix] == L'.')) {
		WCHAR renamed[MAX_PATH];
		const UINT32 kept = ARRAYSIZE(windows) - 1, rest = length - prefix;
		if (kept + rest < MAX_PATH) {
			memcpy(renamed, windows, kept * sizeof(WCHAR));
			memcpy(renamed + kept, text + prefix, rest * sizeof(WCHAR));
			result = WindowsCreateString(renamed, kept + rest, name);
			WindowsDeleteString(found);
			return result;
		}
	}
	*name = found;
	return result;
}

HRESULT STDMETHODCALLTYPE face_trust(struct face *self, int *level)
{
	if (!level)
		return E_POINTER;
	*level = 0;
	return S_OK;
}

HRESULT face_cross(void *object, REFIID iid, void **out)
{
	*out = NULL;
	if (!object)
		return S_OK;
	const HRESULT result = IUnknown_QueryInterface((IUnknown *)object, iid, out);
	return result == E_NOINTERFACE ? face_make(object, iid, FALSE, out) : result;
}

HRESULT face_cross_out(void *object, REFIID iid, void **out)
{
	const HRESULT result = face_cross(object, iid, out);
	face_release(object);
	return result;
}

