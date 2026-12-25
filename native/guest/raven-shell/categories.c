/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the component categories manager (CLSID_StdComponentCategoriesMgr), which says what kinds of things a class can
 * do. The categories are keys of the registry, each with a description for every language; a class lists those it implements and those
 * it needs. */
#include "object.h"

#include <comcat.h>

#define KEY_ROOM 128
#define GUID_ROOM 39
#define IMPLEMENTED L"Implemented Categories"
#define REQUIRED L"Required Categories"

typedef struct {
	Object object;
	Face registrar, information;
} Manager;

/* Identifiers or categories, all read at once. */
typedef struct {
	Object object;
	Face face;
	SIZE_T size;
	ULONG count, room, at;
	BYTE *items;
} List;

/* ---- lists ---- */

static HRESULT append(List *self, const void *item)
{
	if (self->count == self->room) {
		const ULONG room = self->room ? self->room * 2 : 16;
		BYTE *const grown = self->items ? HeapReAlloc(GetProcessHeap(), 0, self->items, room * self->size)
			: HeapAlloc(GetProcessHeap(), 0, room * self->size);
		if (!grown)
			return E_OUTOFMEMORY;
		self->items = grown;
		self->room = room;
	}
	memcpy(self->items + self->count++ * self->size, item, self->size);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE list_next(void *face, ULONG wanted, void *out, ULONG *fetched)
{
	List *const self = OBJECT_OF(List, face);
	const ULONG given = min(wanted, self->count - self->at);
	if (!out)
		return E_POINTER;
	memcpy(out, self->items + self->at * self->size, given * self->size);
	self->at += given;
	if (fetched)
		*fetched = given;
	return given == wanted ? S_OK : S_FALSE;
}

static HRESULT STDMETHODCALLTYPE list_skip(void *face, ULONG count)
{
	List *const self = OBJECT_OF(List, face);
	const ULONG passed = min(count, self->count - self->at);
	self->at += passed;
	return passed == count ? S_OK : S_FALSE;
}

static HRESULT STDMETHODCALLTYPE list_reset(void *face)
{
	OBJECT_OF(List, face)->at = 0;
	return S_OK;
}

static void list_end(Object *object)
{
	HeapFree(GetProcessHeap(), 0, ((List *)object)->items);
}

static List *make_list(const FaceEntry *faces, SIZE_T size)
{
	List *const self = raven_new_object(sizeof *self, faces, list_end);
	if (self)
		self->size = size;
	return self;
}
