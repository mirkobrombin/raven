/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The text services: what stands between the documents of a program and the input methods that write into them. */
#pragma once

#define COBJMACROS
#include <stddef.h>
#include <windows.h>
#include <objbase.h>
#include <olectl.h>
#include <msctf.h>
#include <textstor.h>
#include <ctfutb.h>

#ifndef TF_INVALID_GUIDATOM
#define TF_INVALID_GUIDATOM 0
#endif

#define ALLOC(size) HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size)
#define FREE(block) HeapFree(GetProcessHeap(), 0, block)
#define COUNT(array) (sizeof (array) / sizeof *(array))
#define CALL(object, method, ...) (object)->lpVtbl->method(object, ##__VA_ARGS__)
#define OWNER(type, member, pointer) CONTAINING_RECORD(pointer, type, member)

extern LONG objects;            /* alive, which keep the library loaded */

/* An interface of an object and where it stands in it. */
typedef struct {
	const IID *iid;
	SIZE_T place;
} interface_place;

typedef struct {
	IUnknown unknown;           /* the first interface of the object */
	LONG references;
} counted;

HRESULT find_interface(void *object, const interface_place *places, UINT count, REFIID riid, void **out);

/* The three methods every interface begins with, for the interface that is the given member of an object. The object's first member is its first
 * interface and its second one its references; places lists the interfaces and prefix_free ends it. */
#define UNKNOWN(type, prefix, member, interface_type) \
	static HRESULT WINAPI prefix##_##member##_query(interface_type *iface, REFIID riid, void **out) \
	{ \
		return find_interface(OWNER(type, member, iface), prefix##_places, COUNT(prefix##_places), riid, out); \
	} \
	static ULONG WINAPI prefix##_##member##_add(interface_type *iface) \
	{ \
		return InterlockedIncrement(&OWNER(type, member, iface)->references); \
	} \
	static ULONG WINAPI prefix##_##member##_release(interface_type *iface) \
	{ \
		type *const self = OWNER(type, member, iface); \
		const ULONG left = InterlockedDecrement(&self->references); \
		if (!left) { \
			prefix##_free(self); \
			InterlockedDecrement(&objects); \
		} \
		return left; \
	}

/* ---- lists that programs walk through ---- */

typedef enum {
	LIST_GUIDS,
	LIST_CONTEXTS,
	LIST_DOCUMENTS,
	LIST_RANGES,
	LIST_COMPOSITIONS,
	LIST_PROPERTIES,
	LIST_VALUES,
	LIST_PROFILES,
	LIST_LANGUAGES,
	LIST_PROVIDERS,
	LIST_ELEMENTS,
	LIST_ATTRIBUTES,
	LIST_VIEWS,
	LIST_BAR_ITEMS,
} list_kind;

/* A list of copies of the items; objects among them get a reference more. */
HRESULT create_list(list_kind kind, const void *items, ULONG count, void **out);

/* ---- who listens ---- */

typedef struct {
	IID iid;
	DWORD cookie;
	IUnknown *sink;
} listener;

typedef struct {
	listener *all;
	ULONG count, room;
} listeners;

/* Appends an item of the given size to an array that grows, and gives its place. */
void *grow(void **all, ULONG *count, ULONG *room, SIZE_T size);
DWORD next_cookie(void);
HRESULT add_listener(listeners *self, const IID *const *known, UINT known_count, REFIID iid, IUnknown *sink, DWORD *cookie);
HRESULT drop_listener(listeners *self, DWORD cookie);
void drop_listeners(listeners *self);
/* The first listener of that kind after the one of the cookie, with a reference; listeners may come and go meanwhile. */
void *next_listener(const listeners *self, REFIID iid, DWORD *cookie);

#define FOR_LISTENERS(type, sink, list, iid) \
	for (DWORD cookie_##sink = 0; cookie_##sink != MAXDWORD; cookie_##sink = MAXDWORD) \
		for (type *sink; (sink = next_listener(list, iid, &cookie_##sink)); CALL(sink, Release))

/* VariantCopy, which takes what it only reads as something it could change. */
HRESULT copy_value(VARIANT *to, const VARIANT *from);

/* ---- values with a name, that anyone may watch ---- */

typedef struct compartment compartment;

typedef struct {
	compartment *first;
} compartments;

HRESULT compartments_get(compartments *self, IUnknown *owner, REFGUID name, ITfCompartment **out);
HRESULT compartments_clear(compartments *self, TfClientId client, REFGUID name);
HRESULT compartments_list(const compartments *self, IEnumGUID **out);
void compartments_free(compartments *self);
/* The values of the whole program. */
HRESULT global_compartments(ITfCompartmentMgr **out);

/* ---- the document ---- */

typedef struct manager manager;
typedef struct document document;
typedef struct context context;

HRESULT create_document(manager *own, ITfDocumentMgr **out);
HRESULT create_context(document *own, TfClientId client, IUnknown *source, ITfContext **out, TfEditCookie *cookie);

/* ---- what the library offers ---- */

HRESULT create_manager(IUnknown *outer, REFIID riid, void **out);
HRESULT create_categories(IUnknown *outer, REFIID riid, void **out);
HRESULT create_profiles(IUnknown *outer, REFIID riid, void **out);
HRESULT create_attributes(IUnknown *outer, REFIID riid, void **out);
HRESULT create_bar(IUnknown *outer, REFIID riid, void **out);
HRESULT create_bar_items(IUnknown *outer, REFIID riid, void **out);

/* The manager of this thread, without a reference, or nothing. */
manager *current_manager(void);
void manager_start(void);
/* Who listens to the thread. */
const listeners *manager_sinks(const manager *self);
ITfThreadMgrEx *manager_interface(manager *self);
HRESULT manager_client(manager *self, REFCLSID class, TfClientId *out);

/* The key of a text service in the registry, or one below it. */
void start_default_service(void);
void stop_active_service(void);
LSTATUS open_service(REFCLSID class, const WCHAR *below, BOOL create, HKEY *out);
BOOL next_guid(HKEY key, DWORD *index, GUID *out);
void guid_text(REFGUID guid, WCHAR out[39]);
