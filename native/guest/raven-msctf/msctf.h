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
