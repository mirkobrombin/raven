/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msado15 component: the Connection. */
#include "ado.h"
#include <msdasc.h>

static const CLSID initializer_class = {0x2206cdb0, 0x19c1, 0x11d1, {0x89, 0xe0, 0x00, 0xc0, 0x4f, 0xd7, 0xa8, 0x29}};
static const IID initializer_iid = {0x2206ccb1, 0x19c1, 0x11d1, {0x89, 0xe0, 0x00, 0xc0, 0x4f, 0xd7, 0xa8, 0x29}};

BOOL connection_is_open(const connection *self) { return self->session != NULL; }

static void hang_up(connection *self)
{
	if (self->session)
		IUnknown_Release(self->session);
	if (self->source) {
		IDBInitialize_Uninitialize(self->source);
		IDBInitialize_Release(self->source);
	}
	self->session = NULL;
	self->source = NULL;
	self->level = 0;
}

static void connection_end(object *base)
{
	connection *const self = (connection *)base;
	collection_clear(&self->properties);
	hang_up(self);
	collection_clear(&self->errors);
	sinks_end(&self->listeners);
	release_memory(self->text);
	release_memory(self->provider);
	release_memory(self->database);
	release_memory(self);
}

static HRESULT connection_more(object *base, REFIID riid, void **out)
{
	connection *const self = (connection *)base;
	*out = IsEqualGUID(riid, &IID_ADOConnectionConstruction15) || IsEqualGUID(riid, &IID_ADOConnectionConstruction) ? (void *)&self->construction :
		IsEqualGUID(riid, &IID_IConnectionPointContainer) ? (void *)&self->points : NULL;
	return S_OK;
}

static const kind connection_kind = {"Connection", {&IID__Connection, &IID_Connection15, &IID__ADO}, connection_end, connection_more, -1};

static HRESULT set_text(WCHAR **into, const WCHAR *text)
{
	WCHAR *const made = copy_text(text ? text : L"");
	if (!made)
		return E_OUTOFMEMORY;
	release_memory(*into);
	*into = made;
	return S_OK;
}

static HRESULT give_text(const WCHAR *text, BSTR *out) { return !out ? E_POINTER : (*out = text_of(text)) ? S_OK : E_OUTOFMEMORY; }

static HRESULT give_number(LONG number, LONG *out)
{
	if (!out)
		return E_POINTER;
	*out = number;
	return S_OK;
}

static HRESULT WINAPI connection_get_Properties(_ADOConnection *face, ADOProperties **out)
{
	connection *const self = (connection *)face;
	if (!out)
		return E_POINTER;
	object_add(&self->properties);
	*out = (ADOProperties *)&self->properties;
	return S_OK;
}

static HRESULT WINAPI connection_get_ConnectionString(_ADOConnection *face, BSTR *out)
{
	const connection *const self = (connection *)face;
	IDataInitialize *maker;
	WCHAR *text = NULL;
	if (!out)
		return E_POINTER;
	if (self->source && SUCCEEDED(CoCreateInstance(&initializer_class, NULL, CLSCTX_INPROC_SERVER, &initializer_iid, (void **)&maker))) {
		IDataInitialize_GetInitializationString(maker, (IUnknown *)self->source, FALSE, &text);
		IDataInitialize_Release(maker);
	}
	*out = text_of(text ? text : self->text);
	CoTaskMemFree(text);
	return *out ? S_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI connection_put_ConnectionString(_ADOConnection *face, BSTR text)
{
	connection *const self = (connection *)face;
	return self->session ? fail(adErrObjectOpen) : set_text(&self->text, text);
}

static HRESULT WINAPI connection_get_CommandTimeout(_ADOConnection *face, LONG *out) { return give_number(((connection *)face)->timeout, out); }

static HRESULT WINAPI connection_put_CommandTimeout(_ADOConnection *face, LONG seconds)
{
	if (seconds < 0)
		return fail(adErrInvalidArgument);
	((connection *)face)->timeout = seconds;
	return S_OK;
}

static HRESULT WINAPI connection_get_ConnectionTimeout(_ADOConnection *face, LONG *out) { return give_number(((connection *)face)->connect_timeout, out); }

static HRESULT WINAPI connection_put_ConnectionTimeout(_ADOConnection *face, LONG seconds)
{
	connection *const self = (connection *)face;
	if (self->session)
		return fail(adErrObjectOpen);
	if (seconds < 0)
		return fail(adErrInvalidArgument);
	self->connect_timeout = seconds;
	return S_OK;
}

static HRESULT WINAPI connection_get_Version(_ADOConnection *face, BSTR *out) { return give_text(L"6.1", out); }

static HRESULT WINAPI connection_Close(_ADOConnection *face)
{
	connection *const self = (connection *)face;
	if (!self->session)
		return fail(adErrObjectClosed);
	if (self->level)
		return fail(adErrInTransaction);
	collection_clear(&self->properties);
	hang_up(self);
	connection_event(self, 8, 0, S_OK, NULL, NULL);
	return S_OK;
}

static HRESULT WINAPI connection_Execute(_ADOConnection *face, BSTR text, VARIANT *affected, long options, _ADORecordset **out)
{
	connection *const self = (connection *)face;
	request what = {NULL, NULL, 0, self->timeout, 0, FALSE, (options != -1 && options & adExecuteNoRecords) || !out, NULL, NULL};
	recordset *made = NULL;
	execution *from = NULL;
	IUnknown *rows = NULL;
	LONG count = -1;
	HRESULT status;
	WCHAR *words;
	BSTR given;
	if (out)
		*out = NULL;
	if (!self->session)
		return fail(adErrObjectClosed);
	given = text_of(text);
	if (!will_execute(self, &given, &options, NULL)) {
		SysFreeString(given);
		return fail(adErrOperationCancelled);
	}
	words = statement_text(given ? given : L"", options, FALSE, FALSE, 0);
	SysFreeString(given);
	if (!words)
		return E_OUTOFMEMORY;
	what.text = words;
	collection_clear(&self->errors);
	status = run_request(self, &what, &count, &rows, &from);
	release_memory(words);
	if (SUCCEEDED(status) && affected) {
		VariantClear(affected);
		V_VT(affected) = VT_I4;
		V_I4(affected) = count;
	}
	/* Without rows the recordset that comes back is a closed one. */
	if (SUCCEEDED(status) && out && SUCCEEDED(status = recordset_new(self, &made))) {
		made->source = copy_text(text);
		status = recordset_take(made, rows, from);
		if (SUCCEEDED(status)) {
			made->lock = adLockReadOnly;
			*out = (_ADORecordset *)made;
		} else {
			object_drop(made);
			made = NULL;
		}
	}
	if (rows)
		IUnknown_Release(rows);
	execution_drop(from);
	connection_event(self, 5, count, status, NULL, made);
	return status;
}
