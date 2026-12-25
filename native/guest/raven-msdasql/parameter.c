/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msdasql component: the parameters of a command. */
#include "provider.h"

/* The names a consumer gives to the types of its parameters. */
static const struct {
	const WCHAR *name;
	DBTYPE type;
	BOOL is_long;
} type_names[] = {
	{L"DBTYPE_I1", DBTYPE_I1}, {L"DBTYPE_I2", DBTYPE_I2}, {L"DBTYPE_I4", DBTYPE_I4}, {L"DBTYPE_I8", DBTYPE_I8}, {L"DBTYPE_UI1", DBTYPE_UI1},
	{L"DBTYPE_UI2", DBTYPE_UI2}, {L"DBTYPE_UI4", DBTYPE_UI4}, {L"DBTYPE_UI8", DBTYPE_UI8}, {L"DBTYPE_R4", DBTYPE_R4}, {L"DBTYPE_R8", DBTYPE_R8},
	{L"DBTYPE_CY", DBTYPE_CY}, {L"DBTYPE_DECIMAL", DBTYPE_DECIMAL}, {L"DBTYPE_NUMERIC", DBTYPE_NUMERIC}, {L"DBTYPE_BOOL", DBTYPE_BOOL},
	{L"DBTYPE_ERROR", DBTYPE_ERROR}, {L"DBTYPE_VARIANT", DBTYPE_VARIANT}, {L"DBTYPE_GUID", DBTYPE_GUID}, {L"DBTYPE_DATE", DBTYPE_DATE},
	{L"DBTYPE_DBDATE", DBTYPE_DBDATE}, {L"DBTYPE_DBTIME", DBTYPE_DBTIME}, {L"DBTYPE_DBTIMESTAMP", DBTYPE_DBTIMESTAMP}, {L"DBTYPE_FILETIME", DBTYPE_FILETIME},
	{L"DBTYPE_BSTR", DBTYPE_WSTR}, {L"DBTYPE_CHAR", DBTYPE_STR}, {L"DBTYPE_VARCHAR", DBTYPE_STR}, {L"DBTYPE_LONGVARCHAR", DBTYPE_STR, TRUE},
	{L"DBTYPE_WCHAR", DBTYPE_WSTR}, {L"DBTYPE_WVARCHAR", DBTYPE_WSTR}, {L"DBTYPE_WLONGVARCHAR", DBTYPE_WSTR, TRUE}, {L"DBTYPE_BINARY", DBTYPE_BYTES},
	{L"DBTYPE_VARBINARY", DBTYPE_BYTES}, {L"DBTYPE_LONGVARBINARY", DBTYPE_BYTES, TRUE},
};

void clear_declarations(declaration_list *list)
{
	int index;
	for (index = 0; index < list->count; ++index)
		release_memory(list->items[index].name);
	release_memory(list->items);
	list->items = NULL;
	list->count = 0;
}

static BOOL grow(declaration_list *list, int count)
{
	declaration *made;
	if (count <= list->count)
		return TRUE;
	if (!(made = allocate(count * sizeof *made)))
		return FALSE;
	CopyMemory(made, list->items, list->count * sizeof *made);
	release_memory(list->items);
	list->items = made;
	list->count = count;
	return TRUE;
}

HRESULT declare_parameters(declaration_list *list, DB_UPARAMS count, const DB_UPARAMS *ordinals, const DBPARAMBINDINFO *infos)
{
	DB_UPARAMS index;
	int each;
	if (!count) {
		clear_declarations(list);
		return S_OK;
	}
	if (!ordinals)
		return E_INVALIDARG;
	for (index = 0; index < count; ++index) {
		const int place = (int)ordinals[index] - 1;
		declaration *into;
		if (place < 0 || place >= 0x7fff)
			return E_INVALIDARG;
		if (!infos) {
			if (place < list->count) {
				release_memory(list->items[place].name);
				ZeroMemory(list->items + place, sizeof *list->items);
			}
			continue;
		}
		for (each = 0; each < (int)ARRAYSIZE(type_names); ++each)
			if (infos[index].pwszDataSourceType && !lstrcmpiW(infos[index].pwszDataSourceType, type_names[each].name))
				break;
		if (each == ARRAYSIZE(type_names))
			return DB_E_BADTYPENAME;
		if (!grow(list, place + 1))
			return E_OUTOFMEMORY;
		into = list->items + place;
		release_memory(into->name);
		into->name = copy_text(infos[index].pwszName);
		into->type = type_names[each].type;
		into->flags = infos[index].dwFlags | (type_names[each].is_long ? DBPARAMFLAGS_ISLONG : 0);
		into->size = infos[index].ulParamSize;
		into->precision = infos[index].bPrecision;
		into->scale = infos[index].bScale;
		into->known = TRUE;
	}
	return S_OK;
}
