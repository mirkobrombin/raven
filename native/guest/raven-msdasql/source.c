/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msdasql component: the data source, a connection of ODBC with its properties and what the driver says about itself. */
#include "provider.h"

HRESULT source_query(source *self, REFIID riid, void **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IDBInitialize) ? (void *)&self->starter :
		IsEqualGUID(riid, &IID_IDBProperties) ? (void *)&self->properties : IsEqualGUID(riid, &IID_IPersist) ? (void *)&self->persist :
		IsEqualGUID(riid, &IID_ISupportErrorInfo) ? (void *)&self->support : NULL;
	if (!*out && (IsEqualGUID(riid, &IID_IDBCreateSession) || IsEqualGUID(riid, &IID_IDBInfo))) {
		if (!self->connected)
			return E_UNEXPECTED;
		*out = IsEqualGUID(riid, &IID_IDBInfo) ? (void *)&self->literals : (void *)&self->sessions;
	}
	if (!*out)
		return E_NOINTERFACE;
	source_add(self);
	return S_OK;
}

ULONG source_add(source *self) { return InterlockedIncrement(&self->references); }

static void hang_up(source *self)
{
	if (self->connected)
		SQLDisconnect(self->connection);
	self->connected = FALSE;
	if (self->connection)
		SQLFreeHandle(SQL_HANDLE_DBC, self->connection);
	if (self->environment)
		SQLFreeHandle(SQL_HANDLE_ENV, self->environment);
	self->connection = NULL;
	self->environment = NULL;
}

ULONG source_drop(source *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		hang_up(self);
		bag_end(&self->values);
		release_memory(self);
		InterlockedDecrement(&objects);
	}
	return left;
}

FACE(source, starter, IDBInitialize)
FACE(source, properties, IDBProperties)
FACE(source, sessions, IDBCreateSession)
FACE(source, literals, IDBInfo)
FACE(source, persist, IPersist)

/* Whether a connection string of ODBC assigns a name, "DSN=" for example. */
static BOOL assigns(const WCHAR *text, const WCHAR *name)
{
	const int length = lstrlenW(name);
	BOOL braces = FALSE;
	while (*text) {
		while (*text == ' ' || *text == ';')
			++text;
		if (CompareStringW(LOCALE_INVARIANT, NORM_IGNORECASE, text, min(length, lstrlenW(text)), name, length) == CSTR_EQUAL) {
			const WCHAR *after = text + length;
			while (*after == ' ')
				++after;
			if (*after == '=')
				return TRUE;
		}
		for (; *text && (*text != ';' || braces); ++text)
			braces = *text == '{' ? TRUE : *text == '}' ? FALSE : braces;
	}
	return FALSE;
}

static void add_part(WCHAR *out, const WCHAR *name, const WCHAR *value)
{
	const int length = lstrlenW(out);
	if (!value)
		return;
	if (length && out[length - 1] != ';')
		lstrcatW(out, L";");
	lstrcatW(out, name);
	lstrcatW(out, L"=");
	lstrcatW(out, value);
}

static WCHAR *build_string(const bag *values)
{
	const WCHAR *const given = bag_text(values, &DBPROPSET_DBINIT, DBPROP_INIT_PROVIDERSTRING);
	const WCHAR *const name = bag_text(values, &DBPROPSET_DBINIT, DBPROP_INIT_DATASOURCE);
	const WCHAR *const user = bag_text(values, &DBPROPSET_DBINIT, DBPROP_AUTH_USERID);
	const WCHAR *const password = bag_text(values, &DBPROPSET_DBINIT, DBPROP_AUTH_PASSWORD);
	const WCHAR *const catalog = bag_text(values, &DBPROPSET_DBINIT, DBPROP_INIT_CATALOG);
	const WCHAR *const all[] = {given, name, user, password, catalog};
	size_t letters = 64;
	WCHAR *made;
	int index;
	for (index = 0; index < (int)ARRAYSIZE(all); ++index)
		letters += all[index] ? lstrlenW(all[index]) : 0;
	if (!(made = allocate(letters * sizeof(WCHAR))))
		return NULL;
	/* The driver reads the first assignment of a name, and which source it is comes before all else. */
	if (name && !(given && (assigns(given, L"DSN") || assigns(given, L"DRIVER") || assigns(given, L"FILEDSN"))))
		add_part(made, L"DSN", name);
	if (given) {
		if (*made)
			lstrcatW(made, L";");
		lstrcatW(made, given);
	}
	if (!given || !assigns(given, L"UID"))
		add_part(made, L"UID", user);
	if (!given || !assigns(given, L"PWD"))
		add_part(made, L"PWD", password);
	if (!given || !assigns(given, L"DATABASE"))
		add_part(made, L"DATABASE", catalog);
	return made;
}

static HRESULT WINAPI starter_Initialize(IDBInitialize *face)
{
	source *const self = CONTAINING_RECORD(face, source, starter);
	const VARIANT *const window = bag_find(&self->values, &DBPROPSET_DBINIT, DBPROP_INIT_HWND);
	const LONG prompt = bag_number(&self->values, &DBPROPSET_DBINIT, DBPROP_INIT_PROMPT, DBPROMPT_NOPROMPT);
	const LONG time = bag_number(&self->values, &DBPROPSET_DBINIT, DBPROP_INIT_TIMEOUT, 0);
	const LONG mode = bag_number(&self->values, &DBPROPSET_DBINIT, DBPROP_INIT_MODE, 0);
	HWND parent = V_VT(window) == VT_I8 ? (HWND)(LONG_PTR)V_I8(window) : V_VT(window) == VT_I4 ? (HWND)(LONG_PTR)V_I4(window) : NULL;
	SQLWCHAR *whole;
	WCHAR *wanted;
	SQLSMALLINT length = 0;
	SQLRETURN result;
	HRESULT status;
	if (self->connected)
		return DB_E_ALREADYINITIALIZED;
	if (!SQL_SUCCEEDED(SQLAllocHandle(SQL_HANDLE_ENV, SQL_NULL_HANDLE, &self->environment)))
		return E_OUTOFMEMORY;
	SQLSetEnvAttr(self->environment, SQL_ATTR_ODBC_VERSION, (SQLPOINTER)SQL_OV_ODBC3, 0);
	if (!SQL_SUCCEEDED(SQLAllocHandle(SQL_HANDLE_DBC, self->environment, &self->connection))) {
		hang_up(self);
		return E_OUTOFMEMORY;
	}
	if (time > 0)
		SQLSetConnectAttrW(self->connection, SQL_ATTR_LOGIN_TIMEOUT, (SQLPOINTER)(ULONG_PTR)time, 0);
	if ((mode & DB_MODE_READWRITE) == DB_MODE_READ)
		SQLSetConnectAttrW(self->connection, SQL_ATTR_ACCESS_MODE, (SQLPOINTER)SQL_MODE_READ_ONLY, 0);
	wanted = build_string(&self->values);
	whole = allocate(4096 * sizeof *whole);
	if (!wanted || !whole) {
		release_memory(wanted);
		release_memory(whole);
		hang_up(self);
		return E_OUTOFMEMORY;
	}
	if (!parent && prompt != DBPROMPT_NOPROMPT)
		parent = GetDesktopWindow();
	result = SQLDriverConnectW(self->connection, parent, wanted, SQL_NTS, whole, 4096, &length, prompt == DBPROMPT_PROMPT ? SQL_DRIVER_PROMPT :
		prompt == DBPROMPT_COMPLETE ? SQL_DRIVER_COMPLETE : prompt == DBPROMPT_COMPLETEREQUIRED ? SQL_DRIVER_COMPLETE_REQUIRED : SQL_DRIVER_NOPROMPT);
	if (SQL_SUCCEEDED(result)) {
		VARIANT *const kept = bag_find(&self->values, &DBPROPSET_DBINIT, DBPROP_INIT_PROVIDERSTRING);
		/* From now on the properties say what the driver made of them. */
		if (*whole) {
			VariantClear(kept);
			V_VT(kept) = VT_BSTR;
			V_BSTR(kept) = SysAllocString(whole);
		}
		self->connected = TRUE;
		status = S_OK;
	} else {
		status = result == SQL_NO_DATA ? DB_E_CANCELED : fail(SQL_HANDLE_DBC, self->connection, &IID_IDBInitialize);
		hang_up(self);
	}
	release_memory(wanted);
	release_memory(whole);
	return status;
}

static HRESULT WINAPI starter_Uninitialize(IDBInitialize *face)
{
	source *const self = CONTAINING_RECORD(face, source, starter);
	hang_up(self);
	return S_OK;
}

static IDBInitializeVtbl starter_methods = {starter_QueryInterface, starter_AddRef, starter_Release, starter_Initialize, starter_Uninitialize};
