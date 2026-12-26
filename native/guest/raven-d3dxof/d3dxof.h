/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The first interface to DirectX files (.x), which old games read their scenes with. */
#pragma once

#include "../raven-xfile/xfile.h"

#include <objbase.h>
#include <dxfile.h>

#define ALLOC(size) HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size)
#define FREE(block) HeapFree(GetProcessHeap(), 0, block)
#define COUNT(array) (sizeof (array) / sizeof *(array))

extern LONG objects;            /* alive, which keep the library loaded */

HRESULT code_of(x_result result);

/* The methods every object has. The object's own ids are given; its first member is the interface, then come its references. */
HRESULT find_interface(void *self, REFIID riid, void **out, const IID *const *ids, UINT count);

#define COUNTED(type, prefix, interface_type, ...) \
	static HRESULT WINAPI prefix##_query(interface_type *iface, REFIID riid, void **out) \
	{ \
		static const IID *const ids[] = {&IID_IUnknown, __VA_ARGS__}; \
		return find_interface(iface, riid, out, ids, COUNT(ids)); \
	} \
	static ULONG WINAPI prefix##_add(interface_type *iface) \
	{ \
		return InterlockedIncrement(&((type *)iface)->references); \
	} \
	static ULONG WINAPI prefix##_release(interface_type *iface) \
	{ \
		const ULONG left = InterlockedDecrement(&((type *)iface)->references); \
		if (!left) { \
			prefix##_free((type *)iface); \
			InterlockedDecrement(&objects); \
		} \
		return left; \
	}

/* One object of a file. */
typedef struct {
	IDirectXFileData IDirectXFileData_iface;
	LONG references;
	x_file *file;
	x_object *own;
	UINT next;
} data_object;

HRESULT create_data(x_file *file, x_object *own, IDirectXFileData **out);
/* The object in another file, with all that lies in it, as an object of this one. */
x_result copy_object(x_file *to, const x_object *from, x_object **out);

HRESULT create_enum(x_file *file, IDirectXFileEnumObject **out);
HRESULT create_save(x_file *file, HANDLE target, DXFILEFORMAT format, IDirectXFileSaveObject **out);
