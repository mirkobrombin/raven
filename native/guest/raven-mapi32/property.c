/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mapi32 component: Extended MAPI without a mail client, which can start but has no one to log on to, and the functions on
 * properties and rows that need none. */
#include "mail.h"

HRESULT WINAPI own_MAPIInitialize(void *options) { return S_OK; }

void WINAPI own_MAPIUninitialize(void) {}

HRESULT WINAPI own_MAPILogonEx(ULONG_PTR parent, LPSTR profile, LPSTR password, ULONG flags, IMAPISession **out)
{
	if (out)
		*out = NULL;
	return MAPI_E_LOGON_FAILED;
}

SCODE WINAPI own_ScInitMapiUtil(ULONG flags) { return S_OK; }

void WINAPI own_DeinitMapiUtil(void) {}

ULONG WINAPI own_UlAddRef(void *object) { return object ? IUnknown_AddRef((IUnknown *)object) : 0; }

ULONG WINAPI own_UlRelease(void *object) { return object ? IUnknown_Release((IUnknown *)object) : 0; }

UINT WINAPI own_UFromSz(const char *text)
{
	UINT value = 0;
	for (; text && *text >= '0' && *text <= '9'; ++text)
		value = value * 10 + (*text - '0');
	return value;
}

/* rows */

void WINAPI own_FreePadrlist(ADRLIST *list)
{
	ULONG index;
	if (!list)
		return;
	for (index = 0; index < list->cEntries; ++index)
		own_MAPIFreeBuffer(list->aEntries[index].rgPropVals);
	own_MAPIFreeBuffer(list);
}

/* A set of rows is laid out as a list of addresses. */
void WINAPI own_FreeProws(SRowSet *rows) { own_FreePadrlist((ADRLIST *)rows); }

HRESULT WINAPI own_HrQueryAllRows(IMAPITable *table, SPropTagArray *tags, SRestriction *restriction, SSortOrderSet *order, LONG most, SRowSet **out)
{
	HRESULT result;
	if (!table || !out)
		return MAPI_E_INVALID_PARAMETER;
	*out = NULL;
	if (tags && FAILED(result = table->lpVtbl->SetColumns(table, tags, 0)))
		return result;
	if (restriction && FAILED(result = table->lpVtbl->Restrict(table, restriction, 0)))
		return result;
	if (order && FAILED(result = table->lpVtbl->SortTable(table, order, 0)))
		return result;
	if (FAILED(result = table->lpVtbl->SeekRow(table, BOOKMARK_BEGINNING, 0, NULL)))
		return result;
	return table->lpVtbl->QueryRows(table, most ? most : 0x7fffffff, 0, out);
}

/* properties */

SPropValue *WINAPI own_PpropFindProp(SPropValue *values, ULONG count, ULONG tag)
{
	ULONG index;
	for (index = 0; values && index < count; ++index)
		if (values[index].ulPropTag == tag || (PROP_TYPE(tag) == PT_UNSPECIFIED && PROP_ID(values[index].ulPropTag) == PROP_ID(tag)))
			return values + index;
	return NULL;
}

SPropValue *WINAPI own_LpValFindProp(ULONG tag, ULONG count, SPropValue *values)
{
	ULONG index;
	for (index = 0; values && index < count; ++index)
		if (PROP_ID(values[index].ulPropTag) == PROP_ID(tag))
			return values + index;
	return NULL;
}

HRESULT WINAPI own_HrGetOneProp(IMAPIProp *object, ULONG tag, SPropValue **out)
{
	SPropTagArray tags = {1, {tag}};
	ULONG count = 0;
	HRESULT result = object->lpVtbl->GetProps(object, &tags, 0, &count, out);
	if (SUCCEEDED(result) && (!count || PROP_TYPE((*out)->ulPropTag) == PT_ERROR)) {
		result = count ? (*out)->Value.err : MAPI_E_NOT_FOUND;
		own_MAPIFreeBuffer(*out);
		*out = NULL;
	}
	return result;
}

HRESULT WINAPI own_HrSetOneProp(IMAPIProp *object, SPropValue *value) { return object->lpVtbl->SetProps(object, 1, value, NULL); }

/* What a value points at: how many pieces, of what size each when it is the same, or else 0 for what is measured one by one. */
static ULONG outside_size(const SPropValue *value, const void **from)
{
	*from = NULL;
	switch (PROP_TYPE(value->ulPropTag)) {
	case PT_CLSID: *from = value->Value.lpguid; return sizeof(GUID);
	case PT_STRING8: *from = value->Value.lpszA; return lstrlenA(value->Value.lpszA) + 1;
	case PT_UNICODE: *from = value->Value.lpszW; return (lstrlenW(value->Value.lpszW) + 1) * sizeof(WCHAR);
	case PT_BINARY: *from = value->Value.bin.lpb; return value->Value.bin.cb;
	case PT_MV_SHORT: *from = value->Value.MVi.lpi; return value->Value.MVi.cValues * sizeof(SHORT);
	case PT_MV_LONG: case PT_MV_R4: *from = value->Value.MVl.lpl; return value->Value.MVl.cValues * 4;
	case PT_MV_DOUBLE: case PT_MV_CURRENCY: case PT_MV_APPTIME: case PT_MV_SYSTIME: case PT_MV_I8:
		*from = value->Value.MVdbl.lpdbl;
		return value->Value.MVdbl.cValues * 8;
	case PT_MV_CLSID: *from = value->Value.MVguid.lpguid; return value->Value.MVguid.cValues * sizeof(GUID);
	}
	return 0;
}

/* The lists of texts and bytes, whose pieces are measured one by one. */
static ULONG list_size(const SPropValue *value)
{
	const ULONG count = value->Value.MVbin.cValues;
	ULONG size = 0, index;
	switch (PROP_TYPE(value->ulPropTag)) {
	case PT_MV_STRING8:
		for (index = 0; index < count; ++index)
			size += lstrlenA(value->Value.MVszA.lppszA[index]) + 1;
		return size + count * sizeof(char *);
	case PT_MV_UNICODE:
		for (index = 0; index < count; ++index)
			size += (lstrlenW(value->Value.MVszW.lppszW[index]) + 1) * sizeof(WCHAR);
		return size + count * sizeof(WCHAR *);
	case PT_MV_BINARY:
		for (index = 0; index < count; ++index)
			size += (value->Value.MVbin.lpbin[index].cb + 7) & ~7u;
		return size + count * sizeof(SBinary);
	}
	return 0;
}

ULONG WINAPI own_UlPropSize(SPropValue *value)
{
	const void *from;
	const ULONG size = outside_size(value, &from);
	if (from || size)
		return size;
	switch (PROP_TYPE(value->ulPropTag)) {
	case PT_I2: case PT_BOOLEAN: return 2;
	case PT_LONG: case PT_R4: case PT_ERROR: return 4;
	case PT_DOUBLE: case PT_CURRENCY: case PT_APPTIME: case PT_SYSTIME: case PT_I8: return 8;
	}
	return list_size(value);
}

SCODE WINAPI own_ScCountProps(LONG count, SPropValue *values, ULONG *out)
{
	const void *from;
	ULONG size = 0;
	LONG index;
	if (count <= 0 || !values || !out)
		return MAPI_E_INVALID_PARAMETER;
	for (index = 0; index < count; ++index)
		size += sizeof *values + ((outside_size(values + index, &from) + 7) & ~7u) + ((list_size(values + index) + 7) & ~7u);
	*out = size;
	return S_OK;
}

static void *copy_bytes(BYTE **at, const void *from, ULONG size)
{
	void *const target = *at;
	CopyMemory(target, from, size);
	*at += size;
	return target;
}

/* The pieces of a list go behind the pointers to them. */
static void copy_list(SPropValue *made, const SPropValue *value, BYTE **at)
{
	const ULONG count = value->Value.MVbin.cValues;
	void *const pointers = *at;
	ULONG index;
	made->Value.MVbin.lpbin = pointers;
	*at += count * (PROP_TYPE(value->ulPropTag) == PT_MV_BINARY ? sizeof(SBinary) : sizeof(void *));
	for (index = 0; index < count; ++index) {
		if (PROP_TYPE(value->ulPropTag) == PT_MV_STRING8) {
			const char *const text = value->Value.MVszA.lppszA[index];
			((char **)pointers)[index] = copy_bytes(at, text, lstrlenA(text) + 1);
		} else if (PROP_TYPE(value->ulPropTag) == PT_MV_UNICODE) {
			const WCHAR *const text = value->Value.MVszW.lppszW[index];
			((WCHAR **)pointers)[index] = copy_bytes(at, text, (lstrlenW(text) + 1) * sizeof(WCHAR));
		} else {
			const SBinary *const piece = value->Value.MVbin.lpbin + index;
			((SBinary *)pointers)[index] = (SBinary){piece->cb, copy_bytes(at, piece->lpb, piece->cb)};
			*at += -(ULONG_PTR)*at & 7;
		}
	}
}

SCODE WINAPI own_ScCopyProps(LONG count, SPropValue *values, void *out, ULONG *size)
{
	SPropValue *const made = out;
	BYTE *at = (BYTE *)(made + (count > 0 ? count : 0));
	LONG index;
	if (count <= 0 || !values || !out)
		return MAPI_E_INVALID_PARAMETER;
	for (index = 0; index < count; ++index) {
		const void *from;
		const ULONG length = outside_size(values + index, &from);
		made[index] = values[index];
		if (from) {
			void *const target = copy_bytes(&at, from, length);
			if (PROP_TYPE(values[index].ulPropTag) == PT_BINARY || (PROP_TYPE(values[index].ulPropTag) & MV_FLAG))
				made[index].Value.bin.lpb = target;
			else
				made[index].Value.lpszA = target;
		} else if (list_size(values + index)) {
			copy_list(made + index, values + index, &at);
		}
		at += -(ULONG_PTR)at & 7;
	}
	if (size)
		*size = (ULONG)(at - (BYTE *)out);
	return S_OK;
}
