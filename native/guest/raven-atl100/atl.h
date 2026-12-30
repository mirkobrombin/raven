/* SPDX-License-Identifier: MIT */
#ifndef RAVEN_ATL_H
#define RAVEN_ATL_H

#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <ole2.h>
#include <ocidl.h>
#include <olectl.h>
#include <exdisp.h>

/* The version this is built as: 0x0300 for the atl.dll of Windows, and 0x0800 to 0x0b00 for those that come with programs. */
#ifndef ATL_VERSION
#define ATL_VERSION 0x0a00
#endif

/* The number it gives as its version, and writes before the state of a control. */
#if ATL_VERSION == 0x0300 && defined(_WIN64)
#define ATL_NUMBER 0x0301
#else
#define ATL_NUMBER ATL_VERSION
#endif

/* The classes of the windows that host a control. */
#if ATL_VERSION == 0x0300
#define ATL_WINDOW L"AtlAxWin"
#define ATL_WINDOW_LICENSED L"AtlAxWinLic"
#elif ATL_VERSION == 0x0800
#define ATL_WINDOW L"AtlAxWin80"
#define ATL_WINDOW_LICENSED L"AtlAxWinLic80"
#elif ATL_VERSION == 0x0900
#define ATL_WINDOW L"AtlAxWin90"
#define ATL_WINDOW_LICENSED L"AtlAxWinLic90"
#elif ATL_VERSION == 0x0a00
#define ATL_WINDOW L"AtlAxWin100"
#define ATL_WINDOW_LICENSED L"AtlAxWinLic100"
#else
#define ATL_WINDOW L"AtlAxWin110"
#define ATL_WINDOW_LICENSED L"AtlAxWinLic110"
#endif

/* The shapes programs hand to this library. */

typedef HRESULT (WINAPI atl_creator)(void *, REFIID, void **);
typedef HRESULT (WINAPI atl_creator_arg)(void *, REFIID, void **, DWORD_PTR);

typedef struct
{
	IUnknown *factory;
	DWORD registered;
} atl_object_cache;

/* From ATL 11 on the entries are constant, and what is known of an object at run time lies elsewhere. */
typedef struct
{
	const CLSID *clsid;
	HRESULT (WINAPI *update_registry)(BOOL);
	atl_creator *get_class_object;
	atl_creator *create_instance;
#if ATL_VERSION >= 0x0b00
	atl_object_cache *cache;
#else
	atl_object_cache cached;
#endif
	const WCHAR *(WINAPI *description)(void);
	const void *(WINAPI *categories)(void);
	void (WINAPI *object_main)(BOOL);
} atl_object_entry;

#if ATL_VERSION >= 0x0b00
#define ATL_CACHE(entry) ((entry)->cache)
#else
#define ATL_CACHE(entry) (&(entry)->cached)
#endif

typedef struct
{
	UINT size;
	HINSTANCE type_library_module;
	atl_object_entry **first;
	atl_object_entry **last;
	CRITICAL_SECTION lock;
} atl_com_module;

typedef struct atl_create_data
{
	void *object;
	DWORD thread;
	struct atl_create_data *next;
} atl_create_data;

typedef struct
{
	UINT size;
	CRITICAL_SECTION lock;
	atl_create_data *list;
	ATOM *atoms;
	int atom_count;
	int atom_room;
} atl_win_module;

/* The start of the module that knows the program's instance. */
typedef struct
{
	UINT size;
	HINSTANCE instance;
	HINSTANCE resources;
} atl_base_module;

/* A class of windows, over the one named by `base` when there is that. */
typedef struct
{
	WNDCLASSEXW about;
	const WCHAR *base;
	WNDPROC under;
	const WCHAR *cursor;
	BOOL system_cursor;
	ATOM atom;
	WCHAR made_name[5 + 2 * sizeof(void *)];
} atl_class_w;
typedef struct
{
	WNDCLASSEXA about;
	const char *base;
	WNDPROC under;
	const char *cursor;
	BOOL system_cursor;
	ATOM atom;
	char made_name[5 + 2 * sizeof(void *)];
} atl_class_a;

/* A property of a control: one asked for by number, or with a size one that lies in the object itself. */
typedef struct
{
	const WCHAR *name;
	DISPID id;
	const CLSID *page;
	const IID *interface_id;
	/* The atl.dll of Windows has a wide one. */
#if ATL_VERSION == 0x0300
	DWORD_PTR offset;
#else
	DWORD offset;
#endif
	DWORD size;
	VARTYPE type;
} atl_property;

typedef struct atl_term_entry
{
	void (WINAPI *function)(DWORD_PTR);
	DWORD_PTR argument;
	struct atl_term_entry *next;
} atl_term_entry;

typedef struct
{
	UINT size;
	LONG locks;
	atl_term_entry *terms;
	CRITICAL_SECTION lock;
} atl_module;

/* The whole module of ATL 3. */
typedef struct
{
	UINT size;
	HINSTANCE instance, resources, type_library_module;
	atl_object_entry *objects;
	LONG locks;
	HANDLE heap;
	CRITICAL_SECTION static_lock, window_lock, object_lock;
	DWORD build;
	atl_create_data *windows;
	BOOL destroy_heap;
	GUID *version;
	DWORD heap_mask;
	HANDLE *heaps;
	int heap_count;
	atl_term_entry *terms;
} atl_old_module;

typedef struct
{
	const IID *iid;
	DWORD_PTR data;
	atl_creator_arg *function;
} atl_interface_entry;

typedef struct
{
	int kind;
	const GUID *category;
} atl_category_entry;

typedef struct
{
	const WCHAR *key;
	const WCHAR *value;
} atl_replacement;

typedef struct atl_registrar atl_registrar;
typedef struct
{
	HRESULT (WINAPI *QueryInterface)(atl_registrar *, REFIID, void **);
	ULONG (WINAPI *AddRef)(atl_registrar *);
	ULONG (WINAPI *Release)(atl_registrar *);
	HRESULT (WINAPI *AddReplacement)(atl_registrar *, const WCHAR *, const WCHAR *);
	HRESULT (WINAPI *ClearReplacements)(atl_registrar *);
	HRESULT (WINAPI *ResourceRegisterSz)(atl_registrar *, const WCHAR *, const WCHAR *, const WCHAR *);
	HRESULT (WINAPI *ResourceUnregisterSz)(atl_registrar *, const WCHAR *, const WCHAR *, const WCHAR *);
	HRESULT (WINAPI *FileRegister)(atl_registrar *, const WCHAR *);
	HRESULT (WINAPI *FileUnregister)(atl_registrar *, const WCHAR *);
	HRESULT (WINAPI *StringRegister)(atl_registrar *, const WCHAR *);
	HRESULT (WINAPI *StringUnregister)(atl_registrar *, const WCHAR *);
	HRESULT (WINAPI *ResourceRegister)(atl_registrar *, const WCHAR *, UINT, const WCHAR *);
	HRESULT (WINAPI *ResourceUnregister)(atl_registrar *, const WCHAR *, UINT, const WCHAR *);
} atl_registrar_vtbl;

struct atl_registrar
{
	const atl_registrar_vtbl *vtbl;
	LONG refs;
	struct replacement *replacements;
};

extern BOOL atl_per_user;
extern const IID IID_IRegistrar;
extern const CLSID CLSID_Registrar;

HRESULT atl_registrar_create(REFIID riid, void **out);
HRESULT atl_delete_tree(HKEY parent, const WCHAR *name);
ATOM atl_register_W(atl_class_w *info, HINSTANCE module, WNDPROC *over);
ATOM atl_register_A(atl_class_a *info, HINSTANCE module, WNDPROC *over);
HRESULT atl_register_library(HINSTANCE module, const WCHAR *index);
HRESULT atl_unregister_library(HINSTANCE module, const WCHAR *index);
void WINAPI AtlPixelToHiMetric(const SIZEL *pixels, SIZEL *metric);
HRESULT WINAPI AtlLoadTypeLib(HINSTANCE module, const WCHAR *index, BSTR *path, ITypeLib **out);
HRESULT WINAPI AtlRegisterClassCategoriesHelper(REFCLSID clsid, const atl_category_entry *map, BOOL registering);
HRESULT WINAPI AtlUpdateRegistryFromResourceD(HINSTANCE instance, const WCHAR *name, BOOL registering, const atl_replacement *map, atl_registrar *given);
void *atl_alloc(SIZE_T size);
void atl_free(void *block);

#endif
