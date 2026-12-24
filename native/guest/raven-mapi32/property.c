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
