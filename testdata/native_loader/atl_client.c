/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The atl.dll of Windows as a program built with ATL 3 uses it: a module with its objects, classes of windows, and the properties of a
 * control kept in a stream and in a bag. */
#define COBJMACROS
#include <windows.h>
#include <ole2.h>
#include <ocidl.h>
#include <oaidl.h>
#include "measured_lines.h"
#include "atl_answers.inc"

typedef UINT_PTR word;
static BOOL quiet;
static HMODULE library;
#define FIND(name) ((void *)GetProcAddress(library, name))

/* ---- the structures of ATL 3 ---- */

typedef struct {
	const CLSID *clsid;
	HRESULT (WINAPI *update)(BOOL);
	HRESULT (WINAPI *factory)(void *, REFIID, void **);
	HRESULT (WINAPI *create)(void *, REFIID, void **);
	IUnknown *made;
	DWORD registered;
	const WCHAR *(WINAPI *description)(void);
	const void *(WINAPI *categories)(void);
	void (WINAPI *whole)(BOOL);
} object_entry;

typedef struct {
	UINT size;
	HINSTANCE instance, resources, types;
	object_entry *objects;
	LONG locks;
	HANDLE heap;
	CRITICAL_SECTION one, two, three;
	DWORD build;
	void *windows;
	BOOL destroy;
	GUID *version;
	DWORD mask;
	HANDLE *heaps;
	int count;
	void *terms;
} module_data;

typedef struct { void *object; DWORD thread; void *next; } window_data;
typedef struct {
	WNDCLASSEXW about;
	const WCHAR *base;
	WNDPROC under;
	const WCHAR *cursor;
	BOOL system_cursor;
	ATOM atom;
	WCHAR name[5 + 2 * sizeof(void *)];
} window_class;
typedef struct { const WCHAR *name; DISPID id; const CLSID *page; const IID *face; DWORD_PTR offset; DWORD size; VARTYPE type; } property_entry;
typedef struct { const IID *iid; DWORD_PTR data; void *function; } interface_entry;

static const CLSID one = {0x51f0c0a1, 0x1111, 0x4222, {1, 2, 3, 4, 5, 6, 7, 1}}, two = {0x51f0c0a2, 0x1111, 0x4222, {1, 2, 3, 4, 5, 6, 7, 2}};
static const GUID nothing;

/* ---- an object ---- */

static HRESULT WINAPI simple_query(IUnknown *self, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IClassFactory) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}
static ULONG WINAPI simple_reference(IUnknown *self) { return (void)self, 2; }
static ULONG WINAPI simple_release(IUnknown *self) { return (void)self, quiet ? (void)0 : note("released\n"), 1; }
static IUnknownVtbl simple_table = {simple_query, simple_reference, simple_release};
static IUnknown simple = {&simple_table};

static HRESULT WINAPI update_one(BOOL on) { return note("update one %d\n", on), S_OK; }
static HRESULT WINAPI update_two(BOOL on) { return note("update two %d\n", on), on ? E_ACCESSDENIED : S_OK; }
static HRESULT WINAPI make_factory(void *create, REFIID iid, void **out) { return note("factory %d\n", create != NULL), simple_query(&simple, iid, out); }
static HRESULT WINAPI make(void *outer, REFIID iid, void **out) { return simple_query(outer, iid, out); }
static const WCHAR *WINAPI described(void) { return L"One that is only there inside"; }
static const WCHAR *WINAPI plain(void) { return NULL; }
static const void *WINAPI no_categories(void) { return NULL; }
static void WINAPI whole(BOOL starts) { note("whole %d\n", starts); }
static void WINAPI ends(DWORD_PTR value) { note("ends %d\n", (int)value); }

static object_entry objects[] = {
	{&one, update_one, make_factory, make, NULL, 0, plain, no_categories, whole},
	{&two, update_two, make_factory, make, NULL, 0, described, no_categories, whole},
	{NULL},
};
