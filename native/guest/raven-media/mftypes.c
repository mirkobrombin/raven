/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven Media Foundation component: attributes as bytes, media types wrapped in others, and frame rates. */
#include "mfplat.h"

/* Attributes as bytes ---------------------------------------------------------------------------------------- */

enum { BLOB_MAGIC = 0x494d4641 };

typedef struct {
	UINT32 magic, count;
} blob_header;

typedef struct {
	GUID key;
	UINT64 type;
	union {
		UINT32 number;
		UINT64 large;
		double real;
		struct {
			UINT32 size, offset; /* from the start of the blob */
		} data;
	} value;
} blob_item;

/* What a value takes after the items: nothing for numbers, which are in the item. */
static const void *outside(const PROPVARIANT *value, UINT32 *size)
{
	switch (value->vt) {
	case VT_CLSID: *size = sizeof(GUID); return value->puuid;
	case VT_LPWSTR: *size = (UINT32)((lstrlenW(value->pwszVal) + 1) * sizeof(WCHAR)); return value->pwszVal;
	case VT_VECTOR | VT_UI1: *size = value->caub.cElems; return value->caub.pElems;
	}
	*size = 0;
	return NULL;
}

/* Counts the bytes of the attributes, and writes them when there is a place. Objects have no bytes and are left out. */
static HRESULT write_blob(IMFAttributes *attributes, UINT8 *out, UINT32 room, UINT32 *needed)
{
	UINT32 total, count, kept = 0, place;
	UINT64 end;
	HRESULT status;
	IMFAttributes_LockStore(attributes);
	status = IMFAttributes_GetCount(attributes, &total);
	if (SUCCEEDED(status) && total > MAXLONG / sizeof(blob_item))
		status = E_OUTOFMEMORY;
