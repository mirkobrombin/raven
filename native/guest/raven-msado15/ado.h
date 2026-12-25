/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msado15 component: ActiveX Data Objects over OLE DB. A recordset keeps the rows it has read, so that it moves, sorts, filters and
 * lives on without its connection, and writes changes back as statements of SQL. */
#ifndef RAVEN_MSADO15_ADO_H
#define RAVEN_MSADO15_ADO_H

#define COBJMACROS
#include <windows.h>
#include <oledb.h>
#include <oledberr.h>
#include <msdaguid.h>
#include <ocidl.h>
#include <olectl.h>
#include <shlwapi.h>
#include <stddef.h>
/* The interfaces most programs know: those of ADO 2.8, whose numbers are as wide as pointers. */
#include <tchar.h>
#define _ADOCommand _Command
#define _ADOConnection _Connection
#define _ADORecord _Record
#define _ADOStream _Stream
#define _ADORecordset _Recordset
#define _ADOParameter _Parameter
#define ADOError Error
#define ADOErrors Errors
#define ADOField Field
#define ADOFields Fields
#define ADOParameters Parameters
#define ADOProperty Property
#define ADOProperties Properties
#include <adoint_backcompat.h>

#ifndef CONTAINING_RECORD
#define CONTAINING_RECORD(address, type, field) ((type *)((char *)(address) - offsetof(type, field)))
#endif

extern HINSTANCE module;
extern LONG objects;

/* main.c */
void *allocate(size_t size);
void release_memory(void *block);
WCHAR *copy_text(const WCHAR *text);
BSTR text_of(const WCHAR *text);

/* object.c: what every object of ADO begins with. One with an owner lives as long as the owner does, which its users keep. */
typedef struct object object;

typedef struct {
	const char *name;
	/* The interface of the object and those it extends, the widest first. */
	const IID *iids[6];
	void (*end)(object *self);
	/* The other interfaces of the object. */
	HRESULT (*more)(object *self, REFIID riid, void **out);
	/* The arguments the default member takes itself; any more are for the default member of what it gives: rows("name"). */
	int takes;
	/* What a collection finds the object by. */
	const WCHAR *(*called)(const object *self);
	/* The member whose second argument means everything when it is left out, or none. */
	DISPID whole;
} kind;

struct object {
	IDispatch face;
	ISupportErrorInfo support;
	const kind *is;
	object *owner;
	LONG references;
};
