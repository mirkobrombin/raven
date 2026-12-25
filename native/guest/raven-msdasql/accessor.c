/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msdasql component: the bindings of a consumer, which say what of a value goes where in its memory. */
#include "provider.h"

static BOOL known_type(DBTYPE type)
{
	const DBTYPE base = type & ~DBTYPE_BYREF;
	return (base >= DBTYPE_I2 && base <= DBTYPE_DECIMAL) || (base >= DBTYPE_I1 && base <= DBTYPE_UI8) || base == DBTYPE_GUID ||
		(base >= DBTYPE_BYTES && base <= DBTYPE_NUMERIC) || (base >= DBTYPE_DBDATE && base <= DBTYPE_DBTIMESTAMP) || base == DBTYPE_FILETIME;
}

static BOOL has_length(DBTYPE type)
{
	return type == DBTYPE_STR || type == DBTYPE_WSTR || type == DBTYPE_BYTES;
}

HRESULT accessor_make(accessor_list *list, DBACCESSORFLAGS flags, DBCOUNTITEM count, const DBBINDING *bindings, HACCESSOR *out, DBBINDSTATUS *states)
{
	const DBACCESSORFLAGS kind = flags & (DBACCESSOR_ROWDATA | DBACCESSOR_PARAMETERDATA);
	accessor **grown, *made;
	DBCOUNTITEM index;
	BOOL whole = TRUE;
	int place;
	if (!out || (count && !bindings))
		return E_INVALIDARG;
	*out = 0;
	if (!kind || (flags & ~(DBACCESSOR_ROWDATA | DBACCESSOR_PARAMETERDATA | DBACCESSOR_OPTIMIZED | DBACCESSOR_PASSBYREF)))
		return DB_E_BADACCESSORFLAGS;
	if (flags & DBACCESSOR_PASSBYREF)
		return DB_E_BYREFACCESSORNOTSUPPORTED;
	for (index = 0; index < count; ++index) {
		const DBBINDING *const binding = bindings + index;
		DBBINDSTATUS state = DBBINDSTATUS_OK;
		if (!(binding->dwPart & (DBPART_VALUE | DBPART_LENGTH | DBPART_STATUS)) || !known_type(binding->wType) ||
			((flags & DBACCESSOR_PARAMETERDATA) && !(binding->eParamIO & (DBPARAMIO_INPUT | DBPARAMIO_OUTPUT))) ||
			(binding->dwMemOwner == DBMEMOWNER_PROVIDEROWNED && !(binding->wType & DBTYPE_BYREF) && binding->wType != DBTYPE_BSTR))
			state = DBBINDSTATUS_BADBINDINFO;
		else if (!binding->iOrdinal && (flags & DBACCESSOR_PARAMETERDATA))
			state = DBBINDSTATUS_BADORDINAL;
		/* Values are handed out whole, not as streams. */
		else if (binding->wType == DBTYPE_IUNKNOWN || binding->wType == DBTYPE_IDISPATCH)
			state = DBBINDSTATUS_NOINTERFACE;
		if (states)
			states[index] = state;
		whole &= state == DBBINDSTATUS_OK;
	}
	if (!whole)
		return DB_E_ERRORSOCCURRED;
	if (!(made = allocate(FIELD_OFFSET(accessor, bindings) + (size_t)max(count, 1) * sizeof *bindings)))
		return E_OUTOFMEMORY;
	made->references = 1;
	made->flags = flags;
	made->count = count;
	CopyMemory(made->bindings, bindings, (size_t)count * sizeof *bindings);
	for (place = 0; place < list->count && list->items[place]; ++place)
		;
	if (place == list->count) {
		if (!(grown = allocate((list->count + 8) * sizeof *grown))) {
			release_memory(made);
			return E_OUTOFMEMORY;
		}
		CopyMemory(grown, list->items, list->count * sizeof *grown);
		release_memory(list->items);
		list->items = grown;
		list->count += 8;
	}
	list->items[place] = made;
	*out = place + 1;
	return S_OK;
}

accessor *accessor_find(const accessor_list *list, HACCESSOR handle)
{
	return handle && handle <= (HACCESSOR)list->count ? list->items[handle - 1] : NULL;
}

HRESULT accessor_add(const accessor_list *list, HACCESSOR handle, DBREFCOUNT *count)
{
	accessor *const found = accessor_find(list, handle);
	if (!found)
		return DB_E_BADACCESSORHANDLE;
	++found->references;
	if (count)
		*count = found->references;
	return S_OK;
}
