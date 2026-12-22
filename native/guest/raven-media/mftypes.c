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
	for (int writing = 0; SUCCEEDED(status) && writing < 2; ++writing) {
		place = sizeof(blob_header);
		end = sizeof(blob_header) + (UINT64)kept * sizeof(blob_item);
		count = 0;
		for (UINT32 index = 0; SUCCEEDED(status) && index < total; ++index) {
			PROPVARIANT value;
			blob_item item;
			const void *data;
			UINT32 size;
			PropVariantInit(&value);
			memset(&item, 0, sizeof item);
			if (FAILED(status = IMFAttributes_GetItemByIndex(attributes, index, &item.key, &value)))
				break;
			if (value.vt != VT_UNKNOWN) {
				data = outside(&value, &size);
				item.type = value.vt;
				if (value.vt == VT_UI4)
					item.value.number = value.ulVal;
				else if (value.vt == VT_UI8 || value.vt == VT_R8)
					item.value.large = value.uhVal.QuadPart;
				else {
					item.value.data.size = size;
					item.value.data.offset = (UINT32)end;
				}
				if (writing) {
					memcpy(out + place, &item, sizeof item);
					if (size)
						memcpy(out + end, data, size);
				}
				place += sizeof item;
				end += size;
				++count;
			}
			PropVariantClear(&value);
		}
		if (writing || FAILED(status))
			break;
		kept = count;
		end += (UINT64)kept * sizeof(blob_item);
		if (end > MAXLONG)
			status = E_OUTOFMEMORY;
		else if (needed)
			*needed = (UINT32)end;
		if (!out || FAILED(status))
			break;
		if (room < end)
			status = MF_E_BUFFERTOOSMALL;
		else
			memcpy(out, &(blob_header){BLOB_MAGIC, kept}, sizeof(blob_header));
	}
	IMFAttributes_UnlockStore(attributes);
	return status;
}

__declspec(dllexport) HRESULT WINAPI MFGetAttributesAsBlobSize(IMFAttributes *attributes, UINT32 *size)
{
	return attributes && size ? write_blob(attributes, NULL, 0, size) : E_POINTER;
}

__declspec(dllexport) HRESULT WINAPI MFGetAttributesAsBlob(IMFAttributes *attributes, UINT8 *out, UINT size)
{
	return attributes && out ? write_blob(attributes, out, size, NULL) : E_POINTER;
}
