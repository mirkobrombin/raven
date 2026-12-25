/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven oledb32 component: what OLE DB providers and their consumers share. The conversion of values, the errors with their records, and the
 * making of a data source from a connection string. */
#ifndef RAVEN_OLEDB32_DATA_H
#define RAVEN_OLEDB32_DATA_H

#define COBJMACROS
#include <windows.h>
#include <oledb.h>
#include <oledberr.h>
#include <msdasc.h>
#include <msdaguid.h>
#include <msdasql.h>

#ifndef CONTAINING_RECORD
#define CONTAINING_RECORD(address, type, field) ((type *)((char *)(address) - offsetof(type, field)))
#endif

extern HINSTANCE module;
extern LONG objects;

void *allocate(size_t size);
void release_memory(void *block);

HRESULT create_converter(IUnknown *outer, REFIID riid, void **out);
HRESULT create_errors(IUnknown *outer, REFIID riid, void **out);
HRESULT create_initializer(IUnknown *outer, REFIID riid, void **out);

/* Puts a failure of this library where the caller looks for it. */
HRESULT report(HRESULT status, REFIID iid, const WCHAR *text);
/* What a failure of OLE DB means in words, or NULL. */
const WCHAR *describe(HRESULT status);

/* numeric.c: the 128-bit numbers of databases. A text has at most 60 characters. */
void numeric_to_text(const DB_NUMERIC *value, WCHAR *out);
DBSTATUS text_to_numeric(const WCHAR *text, BYTE precision, BYTE scale, DB_NUMERIC *out);

/* moment.c: points in time as databases write them. */
void moment_to_text(const DBTIMESTAMP *value, BOOL date, BOOL time, WCHAR *out);
BOOL text_to_moment(const WCHAR *text, DBTIMESTAMP *out);
BOOL date_to_moment(DATE date, DBTIMESTAMP *out);
BOOL moment_to_date(const DBTIMESTAMP *value, DATE *out);

#endif
