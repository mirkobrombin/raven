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
