/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msado15 component: the dynamic properties of connections, commands, recordsets and fields, which are those of the provider. */
#include "ado.h"

typedef struct {
	object base;
	WCHAR *name;
	DBTYPE type;
	LONG attributes;
	VARIANT value;
	property_place place;
	BOOL changed;
} property;

static void property_end(object *base)
{
	property *const self = (property *)base;
	if (self->place.provider)
		IUnknown_Release(self->place.provider);
	VariantClear(&self->value);
	release_memory(self->name);
	release_memory(self);
}

static const WCHAR *property_called(const object *base) { return ((const property *)base)->name; }

static const kind property_kind = {"Property", {&IID_Property}, property_end, NULL, -1, property_called};

/* The interfaces that hold properties all look alike: one member that gets some, and one that sets them. */
typedef HRESULT (WINAPI *getter)(void *self, ULONG count, const DBPROPIDSET *sets, ULONG *out_count, DBPROPSET **out);
typedef HRESULT (WINAPI *setter)(void *self, ULONG count, DBPROPSET *sets);

/* Finds the holder's way to get or set. */
static void *holder_member(IUnknown *holder, BOOL set, IUnknown **face)
{
	IDBProperties *source;
	ISessionProperties *session;
	ICommandProperties *command;
	IRowsetInfo *rows;
	*face = NULL;
	if (SUCCEEDED(IUnknown_QueryInterface(holder, &IID_IDBProperties, (void **)&source))) {
		*face = (IUnknown *)source;
		return set ? (void *)source->lpVtbl->SetProperties : (void *)source->lpVtbl->GetProperties;
	}
	if (SUCCEEDED(IUnknown_QueryInterface(holder, &IID_ISessionProperties, (void **)&session))) {
		*face = (IUnknown *)session;
		return set ? (void *)session->lpVtbl->SetProperties : (void *)session->lpVtbl->GetProperties;
	}
	if (SUCCEEDED(IUnknown_QueryInterface(holder, &IID_ICommandProperties, (void **)&command))) {
		*face = (IUnknown *)command;
		return set ? (void *)command->lpVtbl->SetProperties : (void *)command->lpVtbl->GetProperties;
	}
	if (!set && SUCCEEDED(IUnknown_QueryInterface(holder, &IID_IRowsetInfo, (void **)&rows))) {
		*face = (IUnknown *)rows;
		return (void *)rows->lpVtbl->GetProperties;
	}
	return NULL;
}

static HRESULT read_place(const property_place *place, VARIANT *out)
{
	DBPROPIDSET wanted = {(DBPROPID *)&place->id, 1, place->set};
	DBPROPSET *sets = NULL;
	ULONG count = 0;
	IUnknown *face;
	void *const member = holder_member(place->provider, FALSE, &face);
	HRESULT status = E_FAIL;
	if (!member)
		return E_NOINTERFACE;
	((getter)member)(face, 1, &wanted, &count, &sets);
	IUnknown_Release(face);
	if (count && sets && sets->cProperties) {
		status = sets->rgProperties->dwStatus == DBPROPSTATUS_OK ? S_OK : E_FAIL;
		if (SUCCEEDED(status))
			*out = sets->rgProperties->vValue;
		else
			VariantClear(&sets->rgProperties->vValue);
		CoTaskMemFree(sets->rgProperties);
	}
	CoTaskMemFree(sets);
	return status;
}

static HRESULT write_place(const property_place *place, const VARIANT *value)
{
	DBPROP one = {place->id, DBPROPOPTIONS_REQUIRED, DBPROPSTATUS_OK, DB_NULLID, *value};
	DBPROPSET set = {&one, 1, place->set};
	IUnknown *face;
	void *const member = holder_member(place->provider, TRUE, &face);
	HRESULT status;
	if (!member)
		return fail(adErrPropNotSettable);
	status = ((setter)member)(face, 1, &set);
	IUnknown_Release(face);
	return SUCCEEDED(status) ? S_OK : fail(one.dwStatus == DBPROPSTATUS_BADVALUE ? adErrPropInvalidValue : adErrPropNotSettable);
}

static HRESULT WINAPI property_get_Value(ADOProperty *face, VARIANT *out)
{
	const property *const self = (property *)face;
	if (!out)
		return E_POINTER;
	VariantInit(out);
	if (self->place.provider && SUCCEEDED(read_place(&self->place, out)))
		return S_OK;
	return VariantCopy(out, (VARIANT *)&self->value);
}

static HRESULT WINAPI property_put_Value(ADOProperty *face, VARIANT value)
{
	property *const self = (property *)face;
	VARIANT given;
	HRESULT status = S_OK;
	VariantInit(&given);
	if (self->attributes == adPropRead || !(self->attributes & adPropWrite))
		return fail(adErrPropNotSettable);
	if (V_VT(&value) == VT_NULL || self->type == DBTYPE_EMPTY || self->type == DBTYPE_VARIANT)
		VariantCopyInd(&given, &value);
	else if (FAILED(VariantChangeType(&given, &value, 0, self->type)))
		return fail(adErrPropInvalidValue);
	if (self->place.provider)
		status = write_place(&self->place, &given);
	if (FAILED(status)) {
		VariantClear(&given);
		return status;
	}
	VariantClear(&self->value);
	self->value = given;
	self->changed = TRUE;
	return S_OK;
}

static HRESULT WINAPI property_get_Name(ADOProperty *face, BSTR *out)
{
	return !out ? E_POINTER : (*out = text_of(((property *)face)->name)) ? S_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI property_get_Type(ADOProperty *face, DataTypeEnum *out)
{
	if (!out)
		return E_POINTER;
	*out = (DataTypeEnum)((property *)face)->type;
	return S_OK;
}

static HRESULT WINAPI property_get_Attributes(ADOProperty *face, long *out)
{
	if (!out)
		return E_POINTER;
	*out = ((property *)face)->attributes;
	return S_OK;
}

static HRESULT WINAPI property_put_Attributes(ADOProperty *face, long attributes)
{
	((property *)face)->attributes = attributes;
	return S_OK;
}

static PropertyVtbl property_methods = {OBJECT_METHODS, property_get_Value, property_put_Value, property_get_Name, property_get_Type,
	property_get_Attributes, property_put_Attributes};

static const kind properties_kind = {"Properties", {&IID_Properties, &IID__ADOCollection}, NULL, NULL, 1};

static HRESULT WINAPI properties_get_Item(ADOProperties *face, VARIANT index, ADOProperty **out)
{
	return collection_item((collection *)face, &index, (void **)out);
}

static PropertiesVtbl properties_methods = {COLLECTION_METHODS, properties_get_Item};

void properties_start(collection *self, object *owner) { object_start(&self->base, &properties_methods, &properties_kind, owner); }

HRESULT properties_add(collection *self, const WCHAR *name, DBTYPE type, LONG attributes, const VARIANT *value, const property_place *place)
{
	property *const made = allocate(sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	object_start(&made->base, &property_methods, &property_kind, NULL);
	if (!(made->name = copy_text(name))) {
		object_drop(made);
		return E_OUTOFMEMORY;
	}
	made->type = type;
	made->attributes = attributes;
	if (value)
		VariantCopy(&made->value, (VARIANT *)value);
	if (place)
		made->place = *place;
	if (made->place.provider)
		IUnknown_AddRef(made->place.provider);
	if (FAILED(collection_add(self, &made->base))) {
		object_drop(made);
		return E_OUTOFMEMORY;
	}
	return S_OK;
}

/* DBPROPFLAGS_READ and _WRITE are what ADO calls the same; whether a property is required it says in bits of its own. */
void properties_fill(collection *self, IDBProperties *describer, IUnknown *holder, const DBPROPIDSET *sets, ULONG count)
{
	DBPROPINFOSET *infos = NULL;
	OLECHAR *texts = NULL;
	ULONG found = 0, set, index;
	if (!describer || FAILED(IDBProperties_GetPropertyInfo(describer, count, (DBPROPIDSET *)sets, &found, &infos, &texts)))
		return;
	for (set = 0; set < found; ++set) {
		for (index = 0; index < infos[set].cPropertyInfos; ++index) {
			DBPROPINFO *const info = infos[set].rgPropertyInfos + index;
			const property_place place = {holder, infos[set].guidPropertySet, info->dwPropertyID};
			VARIANT name;
			V_VT(&name) = VT_BSTR;
			V_BSTR(&name) = SysAllocString(info->pwszDescription);
			if (info->pwszDescription && collection_find(self, &name) < 0)
				properties_add(self, info->pwszDescription, info->vtType, (info->dwFlags & (adPropRead | adPropWrite)) |
					(info->dwFlags & DBPROPFLAGS_REQUIRED ? adPropRequired : adPropOptional), NULL, &place);
			VariantClear(&name);
			VariantClear(&info->vValues);
		}
		CoTaskMemFree(infos[set].rgPropertyInfos);
	}
	CoTaskMemFree(infos);
	CoTaskMemFree(texts);
}

HRESULT properties_apply(collection *self, IUnknown *holder)
{
	HRESULT status = S_OK;
	int index;
	for (index = 0; index < self->count; ++index) {
		property *const each = (property *)self->items[index];
		if (each->changed && each->place.id) {
			const property_place place = {holder, each->place.set, each->place.id};
			const HRESULT done = write_place(&place, &each->value);
			status = FAILED(done) ? done : status;
		}
	}
	return status;
}
