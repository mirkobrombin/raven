/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msdasql component: the results of a command that has more than one. */
#include "provider.h"

typedef struct {
	IMultipleResults face;
	ISupportErrorInfo support;
	LONG references;
	session *owner;
	IUnknown *maker;
	statement *from;
	bag values;
	BOOL begun;
} results;

static HRESULT results_query(results *self, REFIID riid, void **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IMultipleResults) ? (void *)&self->face :
		IsEqualGUID(riid, &IID_ISupportErrorInfo) ? (void *)&self->support : NULL;
	if (!*out)
		return E_NOINTERFACE;
	InterlockedIncrement(&self->references);
	return S_OK;
}

static ULONG results_add(results *self) { return InterlockedIncrement(&self->references); }

static ULONG results_drop(results *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (left)
		return left;
	statement_drop(self->from);
	bag_end(&self->values);
	if (self->maker)
		IUnknown_Release(self->maker);
	session_drop(self->owner);
	release_memory(self);
	InterlockedDecrement(&objects);
	return 0;
}

FACE(results, face, IMultipleResults)
FACE(results, support, ISupportErrorInfo)

static HRESULT WINAPI face_GetResult(IMultipleResults *face, IUnknown *outer, DBRESULTFLAG flag, REFIID riid, DBROWCOUNT *affected, IUnknown **out)
{
	results *const self = CONTAINING_RECORD(face, results, face);
	SQLSMALLINT columns = 0;
	SQLLEN count = -1;
	if (out)
		*out = NULL;
	if (affected)
		*affected = DB_COUNTUNAVAILABLE;
	if (outer)
		return DB_E_NOAGGREGATION;
	if (self->from->finished)
		return DB_S_NORESULT;
	if (self->begun) {
		/* The rows of the last result are gone once the statement moves on; the prepared statement counts as a user as well. */
		if (!statement_more(self->from))
			return self->from->broken ? fail(SQL_HANDLE_STMT, self->from->handle, &IID_IMultipleResults) : DB_S_NORESULT;
	}
	self->begun = TRUE;
	SQLNumResultCols(self->from->handle, &columns);
	if (columns)
		return out && !IsEqualGUID(riid, &IID_NULL) ? statement_rowset(self->owner, self->maker, self->from, &self->values, riid, out) : S_OK;
	if (affected && SQL_SUCCEEDED(SQLRowCount(self->from->handle, &count)) && count >= 0)
		*affected = count;
	return S_OK;
}

static IMultipleResultsVtbl face_methods = {face_QueryInterface, face_AddRef, face_Release, face_GetResult};

static HRESULT WINAPI support_Interface(ISupportErrorInfo *face, REFIID riid) { return S_OK; }

static ISupportErrorInfoVtbl support_methods = {support_QueryInterface, support_AddRef, support_Release, support_Interface};

HRESULT create_results(session *owner, IUnknown *maker, statement *from, const bag *values, REFIID riid, IUnknown **out)
{
	results *const self = allocate(sizeof *self);
	HRESULT status;
	int index;
	if (!self)
		return E_OUTOFMEMORY;
	self->face.lpVtbl = &face_methods;
	self->support.lpVtbl = &support_methods;
	self->references = 1;
	self->owner = owner;
	session_add(owner);
	if ((self->maker = maker))
		IUnknown_AddRef(maker);
	statement_add(self->from = from);
	InterlockedIncrement(&objects);
	status = bag_start(&self->values, rowset_properties, rowset_property_count);
	for (index = 0; SUCCEEDED(status) && index < rowset_property_count; ++index)
		VariantCopy(self->values.values + index, values->values + index);
	if (SUCCEEDED(status))
		status = results_query(self, riid, (void **)out);
	results_drop(self);
	return status;
}
