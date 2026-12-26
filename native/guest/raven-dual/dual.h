/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the libraries of dual interfaces share: objects whose methods stand in a table for programs and answer to names for scripts. */
#ifndef RAVEN_DUAL_H
#define RAVEN_DUAL_H

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <ole2.h>

extern LONG objects;

void *allocate(SIZE_T size);
void release_memory(void *memory);
HRESULT give_text(BSTR *out, const WCHAR *text);

/* A member of an interface, for callers that go by name: its name, its place in the table of methods, what it takes and what it gives. The
 * letters are s for text, l for a number, b for a truth value, c for a byte, d for a date, v for any value, p for a place of one and u for an
 * object; m is a number that is -1 and o a truth value that is true when a caller leaves it out. Only the last arguments may be left out: one of
 * the letter v then arrives as a missing value and any other as zero.
 * The number is the one the interface's own library gives it, or zero for one more than its place in the table of members. */
typedef struct {
	const WCHAR *name;
	WORD place, kind;
	const char *takes;
	char gives;
	int optional;
	DISPID id;
} member;

/* ---- what all objects begin with ---- */

typedef struct thing thing;

typedef struct {
	/* The interfaces it answers to, the last of them its own, and their members by name. */
	const IID *faces[4];
	const member *members;
	int count;
	void (*end)(thing *self);
	/* What else it answers to, or NULL. */
	HRESULT (*more)(thing *self, REFIID riid, void **out);
	/* The member meant when a script names none; Item when it is not told. */
	const WCHAR *value;
	/* What scripts are told its type is, or NULL. */
	const WCHAR *type;
} thing_kind;

struct thing {
	const void *methods;
	LONG references;
	const thing_kind *kind;
};

HRESULT WINAPI thing_QueryInterface(void *self, REFIID riid, void **out);
ULONG WINAPI thing_AddRef(void *self);
ULONG WINAPI thing_Release(void *self);
HRESULT WINAPI thing_GetTypeInfoCount(void *self, UINT *count);
HRESULT WINAPI thing_GetTypeInfo(void *self, UINT index, LCID locale, ITypeInfo **out);
HRESULT WINAPI thing_GetIDsOfNames(void *self, REFIID riid, LPOLESTR *names, UINT count, LCID locale, DISPID *ids);
HRESULT WINAPI thing_Invoke(void *self, DISPID id, REFIID riid, LCID locale, WORD flags, DISPPARAMS *params, VARIANT *out, EXCEPINFO *info, UINT *wrong);
void *thing_new(SIZE_T size, const void *methods, const thing_kind *kind);

#define BASE \
	(void *)thing_QueryInterface, (void *)thing_AddRef, (void *)thing_Release, (void *)thing_GetTypeInfoCount, (void *)thing_GetTypeInfo, \
		(void *)thing_GetIDsOfNames, (void *)thing_Invoke

/* A list of objects a program walks through; it takes the references over. */
HRESULT list_objects(IDispatch **items, int count, IUnknown **out);
/* The same with values of any kind, which it takes over too. */
HRESULT list_values(VARIANT *items, int count, IUnknown **out);

/* The object that makes others of a class, for DllGetClassObject. */
HRESULT class_object(HRESULT (*create)(IDispatch **out), REFIID riid, void **out);

#endif
