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

static HRESULT read_item(IMFAttributes *attributes, const UINT8 *bytes, UINT size, const blob_item *item)
{
	const UINT8 *data = bytes + item->value.data.offset;
	PROPVARIANT value;
	PropVariantInit(&value);
	value.vt = (VARTYPE)item->type;
	switch (item->type) {
	case VT_UI4: value.ulVal = item->value.number; return IMFAttributes_SetItem(attributes, &item->key, &value);
	case VT_UI8:
	case VT_R8: value.uhVal.QuadPart = item->value.large; return IMFAttributes_SetItem(attributes, &item->key, &value);
	}
	if (item->value.data.offset > size || item->value.data.size > size - item->value.data.offset)
		return E_INVALIDARG;
	if (item->type == VT_CLSID) {
		GUID guid;
		if (item->value.data.size != sizeof guid)
			return E_INVALIDARG;
		memcpy(&guid, data, sizeof guid);
		return IMFAttributes_SetGUID(attributes, &item->key, &guid);
	}
	if (item->type == (VT_VECTOR | VT_UI1))
		return IMFAttributes_SetBlob(attributes, &item->key, data, item->value.data.size);
	if (item->type == VT_LPWSTR) {
		const UINT32 length = item->value.data.size / sizeof(WCHAR);
		WCHAR *text;
		HRESULT status;
		if (!length || item->value.data.size % sizeof(WCHAR))
			return E_INVALIDARG;
		if (!(text = LocalAlloc(LMEM_FIXED, item->value.data.size)))
			return E_OUTOFMEMORY;
		memcpy(text, data, item->value.data.size);
		text[length - 1] = 0;
		status = IMFAttributes_SetString(attributes, &item->key, text);
		LocalFree(text);
		return status;
	}
	return E_INVALIDARG;
}

__declspec(dllexport) HRESULT WINAPI MFInitAttributesFromBlob(IMFAttributes *attributes, const UINT8 *bytes, UINT size)
{
	blob_header header;
	HRESULT status;
	if (!attributes || !bytes)
		return E_POINTER;
	if (size < sizeof header)
		return E_INVALIDARG;
	memcpy(&header, bytes, sizeof header);
	if (header.magic != BLOB_MAGIC || header.count > (size - sizeof header) / sizeof(blob_item))
		return MF_E_UNEXPECTED;
	status = IMFAttributes_DeleteAllItems(attributes);
	for (UINT32 index = 0; SUCCEEDED(status) && index < header.count; ++index) {
		blob_item item;
		memcpy(&item, bytes + sizeof header + index * sizeof item, sizeof item);
		status = read_item(attributes, bytes, size, &item);
	}
	return status;
}

/* In a stream the bytes follow their count; the objects come after them when the caller asks for references to them. */
static HRESULT write_objects(IMFAttributes *attributes, IStream *stream)
{
	UINT32 total, found = 0;
	HRESULT status = IMFAttributes_GetCount(attributes, &total);
	for (int writing = 0; SUCCEEDED(status) && writing < 2; ++writing) {
		for (UINT32 index = 0; SUCCEEDED(status) && index < total; ++index) {
			PROPVARIANT value;
			GUID key;
			PropVariantInit(&value);
			if (FAILED(status = IMFAttributes_GetItemByIndex(attributes, index, &key, &value)))
				break;
			if (value.vt == VT_UNKNOWN && value.punkVal && !writing)
				++found;
			else if (value.vt == VT_UNKNOWN && value.punkVal && SUCCEEDED(status = IStream_Write(stream, &key, sizeof key, NULL)))
				status = CoMarshalInterface(stream, &IID_IUnknown, value.punkVal, MSHCTX_INPROC, NULL, MSHLFLAGS_NORMAL);
			PropVariantClear(&value);
		}
		if (SUCCEEDED(status) && !writing)
			status = IStream_Write(stream, &found, sizeof found, NULL);
	}
	return status;
}

static HRESULT read_exactly(IStream *stream, void *out, ULONG size)
{
	ULONG given = 0;
	const HRESULT status = IStream_Read(stream, out, size, &given);
	return FAILED(status) ? status : given == size ? S_OK : MF_E_UNEXPECTED;
}
