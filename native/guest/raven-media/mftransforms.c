/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven Media Foundation component: the transforms programs register, for the machine in the registry or for their own process, and
 * the search among them. The machine's lie under HKEY_CLASSES_ROOT\MediaFoundation\Transforms, each under its class identifier without
 * braces, and Categories\<category>\<class> names those of each category. */
#include "mfplat.h"
#include "mfactivate.h"

#define EXPORT __declspec(dllexport)
#define TRANSFORMS L"MediaFoundation\\Transforms\\"
#define CATEGORIES L"MediaFoundation\\Transforms\\Categories\\"

enum { TAKES, MAKES, GUID_TEXT = 37, KINDS = MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_HARDWARE };

typedef struct transform {
	struct transform *next;
	CLSID id;
	GUID category;
	WCHAR *name;
	UINT32 flags;
	/* What it takes and what it makes. */
	MFT_REGISTER_TYPE_INFO *types[2];
	UINT32 counts[2];
	IMFAttributes *attributes;
	/* Makes a transform of this process; without it COM does, from the class. */
	IClassFactory *factory;
} transform;

/* Those of this process, the last registered first. */
static SRWLOCK lock = SRWLOCK_INIT;
static transform *locals;

/* ---- one of them ---- */

static void free_transform(transform *self)
{
	if (self->factory)
		IClassFactory_Release(self->factory);
	if (self->attributes)
		IMFAttributes_Release(self->attributes);
	CoTaskMemFree(self->name);
	CoTaskMemFree(self->types[TAKES]);
	CoTaskMemFree(self->types[MAKES]);
	CoTaskMemFree(self);
}

static void free_transforms(transform *first)
{
	while (first) {
		transform *const next = first->next;
		free_transform(first);
		first = next;
	}
}

static void *copy(const void *bytes, SIZE_T size)
{
	void *const made = CoTaskMemAlloc(size ? size : 1);
	if (made && size)
		memcpy(made, bytes, size);
	return made;
}

static transform *new_transform(REFCLSID id, REFGUID category, const WCHAR *name, UINT32 flags, const MFT_REGISTER_TYPE_INFO *const types[2],
	const UINT32 counts[2])
{
	transform *const self = CoTaskMemAlloc(sizeof *self);
	unsigned side;
	if (!self)
		return NULL;
	memset(self, 0, sizeof *self);
	self->id = *id;
	self->category = *category;
	self->flags = flags;
	self->name = copy(name, (lstrlenW(name) + 1) * sizeof *name);
	for (side = TAKES; side <= MAKES; ++side) {
		self->counts[side] = counts[side];
		self->types[side] = copy(types[side], counts[side] * sizeof *types[side]);
	}
	if (self->name && self->types[TAKES] && self->types[MAKES])
		return self;
	free_transform(self);
	return NULL;
}

/* ---- those of the machine ---- */

static WCHAR *put_guid(WCHAR *out, REFGUID id)
{
	WCHAR braced[GUID_TEXT + 2];
	StringFromGUID2(id, braced, GUID_TEXT + 2);
	lstrcpynW(out, braced + 1, GUID_TEXT);
	return out + GUID_TEXT - 1;
}
