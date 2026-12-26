/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "object.h"

HRESULT STDMETHODCALLTYPE raven_face_query(void *face, REFIID iid, void **out)
{
	Object *const self = ((Face *)face)->object;
	if (!out)
		return E_POINTER;
	*out = NULL;
	for (const FaceEntry *entry = self->faces; entry->iid; ++entry)
		if (IsEqualIID(iid, entry->iid) || (entry == self->faces && IsEqualIID(iid, &IID_IUnknown))) {
			*out = (char *)self + entry->offset;
			InterlockedIncrement(&self->references);
			return S_OK;
		}
	return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE raven_face_reference(void *face)
{
	return (ULONG)InterlockedIncrement(&((Face *)face)->object->references);
}

static ULONG release(Object *self)
{
	const LONG left = InterlockedDecrement(&self->references);
	if (!left) {
		if (self->end)
			self->end(self);
		HeapFree(GetProcessHeap(), 0, self);
	}
	return (ULONG)left;
}

ULONG STDMETHODCALLTYPE raven_face_release(void *face)
{
	return release(((Face *)face)->object);
}

void *raven_new_object(SIZE_T size, const FaceEntry *faces, void (*end)(Object *self))
{
	Object *const self = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size);
	if (!self)
		return NULL;
	self->references = 1;
	self->faces = faces;
	self->end = end;
	for (const FaceEntry *entry = faces; entry->iid; ++entry) {
		Face *const face = (Face *)((char *)self + entry->offset);
		face->methods = entry->methods;
		face->object = self;
	}
	return self;
}

HRESULT raven_hand_out(void *object, REFIID iid, void **out)
{
	Object *const self = object;
	HRESULT status;
	if (!self)
		return E_OUTOFMEMORY;
	status = raven_face_query((char *)self + self->faces->offset, iid, out);
	release(self);
	return status;
}

WCHAR *raven_text(const WCHAR *text)
{
	const SIZE_T size = text ? ((SIZE_T)lstrlenW(text) + 1) * sizeof(WCHAR) : 0;
	WCHAR *const copy = size ? CoTaskMemAlloc(size) : NULL;
	if (copy)
		memcpy(copy, text, size);
	return copy;
}

HRESULT raven_keep_text(WCHAR **place, const WCHAR *text)
{
	WCHAR *const copy = raven_text(text);
	if (text && !copy)
		return E_OUTOFMEMORY;
	CoTaskMemFree(*place);
	*place = copy;
	return S_OK;
}
