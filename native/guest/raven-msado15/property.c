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
