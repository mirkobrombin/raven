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
