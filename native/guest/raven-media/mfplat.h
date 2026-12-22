/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven Media Foundation component: what the parts of mfplat.dll share. */
#pragma once

#define INITGUID
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <propvarutil.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* The errors of the device manager, which mferror.h does not have. */
#define DXGI_DEVICE_NOT_INITIALIZED ((HRESULT)0x80041000)
#define DXGI_NEW_VIDEO_DEVICE ((HRESULT)0x80041001)
#define DXGI_VIDEO_DEVICE_LOCKED ((HRESULT)0x80041002)

static inline BOOL guid_equal(REFGUID left, REFGUID right)
{
	return !memcmp(left, right, sizeof(GUID));
}

/* Between the first MFStartup and the last MFShutdown, or while a component holds the platform. */
BOOL platform_running(void);
/* Drops the work that waits for a time or an event. */
void cancel_waiting_items(void);

/* The attribute methods of an object that keeps its attributes in a store of its own, its member `attributes`. */
#define FORWARD(prefix, iface, type, name, parameters, arguments) \
static HRESULT WINAPI prefix##_##name parameters { IMFAttributes *store = ((type *)self)->attributes; return store->lpVtbl->name arguments; }
#define FORWARD_ATTRIBUTES(prefix, iface, type) \
FORWARD(prefix, iface, type, GetItem, (iface *self, REFGUID key, PROPVARIANT *value), (store, key, value)) \
FORWARD(prefix, iface, type, GetItemType, (iface *self, REFGUID key, MF_ATTRIBUTE_TYPE *kind), (store, key, kind)) \
FORWARD(prefix, iface, type, CompareItem, (iface *self, REFGUID key, REFPROPVARIANT value, WINBOOL *result), (store, key, value, result)) \
FORWARD(prefix, iface, type, Compare, (iface *self, IMFAttributes *theirs, MF_ATTRIBUTES_MATCH_TYPE mode, WINBOOL *result), (store, theirs, mode, result)) \
FORWARD(prefix, iface, type, GetUINT32, (iface *self, REFGUID key, UINT32 *value), (store, key, value)) \
FORWARD(prefix, iface, type, GetUINT64, (iface *self, REFGUID key, UINT64 *value), (store, key, value)) \
FORWARD(prefix, iface, type, GetDouble, (iface *self, REFGUID key, double *value), (store, key, value)) \
FORWARD(prefix, iface, type, GetGUID, (iface *self, REFGUID key, GUID *value), (store, key, value)) \
FORWARD(prefix, iface, type, GetStringLength, (iface *self, REFGUID key, UINT32 *length), (store, key, length)) \
FORWARD(prefix, iface, type, GetString, (iface *self, REFGUID key, LPWSTR value, UINT32 size, UINT32 *length), (store, key, value, size, length)) \
FORWARD(prefix, iface, type, GetAllocatedString, (iface *self, REFGUID key, LPWSTR *value, UINT32 *length), (store, key, value, length)) \
FORWARD(prefix, iface, type, GetBlobSize, (iface *self, REFGUID key, UINT32 *size), (store, key, size)) \
FORWARD(prefix, iface, type, GetBlob, (iface *self, REFGUID key, UINT8 *value, UINT32 size, UINT32 *written), (store, key, value, size, written)) \
FORWARD(prefix, iface, type, GetAllocatedBlob, (iface *self, REFGUID key, UINT8 **value, UINT32 *size), (store, key, value, size)) \
FORWARD(prefix, iface, type, GetUnknown, (iface *self, REFGUID key, REFIID iid, LPVOID *value), (store, key, iid, value)) \
FORWARD(prefix, iface, type, SetItem, (iface *self, REFGUID key, REFPROPVARIANT value), (store, key, value)) \
FORWARD(prefix, iface, type, DeleteItem, (iface *self, REFGUID key), (store, key)) \
FORWARD(prefix, iface, type, DeleteAllItems, (iface *self), (store)) \
FORWARD(prefix, iface, type, SetUINT32, (iface *self, REFGUID key, UINT32 value), (store, key, value)) \
FORWARD(prefix, iface, type, SetUINT64, (iface *self, REFGUID key, UINT64 value), (store, key, value)) \
FORWARD(prefix, iface, type, SetDouble, (iface *self, REFGUID key, double value), (store, key, value)) \
FORWARD(prefix, iface, type, SetGUID, (iface *self, REFGUID key, REFGUID value), (store, key, value)) \
FORWARD(prefix, iface, type, SetString, (iface *self, REFGUID key, LPCWSTR value), (store, key, value)) \
FORWARD(prefix, iface, type, SetBlob, (iface *self, REFGUID key, const UINT8 *value, UINT32 size), (store, key, value, size)) \
FORWARD(prefix, iface, type, SetUnknown, (iface *self, REFGUID key, IUnknown *value), (store, key, value)) \
FORWARD(prefix, iface, type, LockStore, (iface *self), (store)) \
FORWARD(prefix, iface, type, UnlockStore, (iface *self), (store)) \
FORWARD(prefix, iface, type, GetCount, (iface *self, UINT32 *count), (store, count)) \
FORWARD(prefix, iface, type, GetItemByIndex, (iface *self, UINT32 index, GUID *key, PROPVARIANT *value), (store, index, key, value)) \
FORWARD(prefix, iface, type, CopyAllItems, (iface *self, IMFAttributes *destination), (store, destination))

/* The same methods in the order of the interface's table. */
#define ATTRIBUTE_METHODS(prefix) \
	prefix##_GetItem, prefix##_GetItemType, prefix##_CompareItem, prefix##_Compare, prefix##_GetUINT32, prefix##_GetUINT64, prefix##_GetDouble, \
	prefix##_GetGUID, prefix##_GetStringLength, prefix##_GetString, prefix##_GetAllocatedString, prefix##_GetBlobSize, prefix##_GetBlob, \
	prefix##_GetAllocatedBlob, prefix##_GetUnknown, prefix##_SetItem, prefix##_DeleteItem, prefix##_DeleteAllItems, prefix##_SetUINT32, \
	prefix##_SetUINT64, prefix##_SetDouble, prefix##_SetGUID, prefix##_SetString, prefix##_SetBlob, prefix##_SetUnknown, prefix##_LockStore, \
	prefix##_UnlockStore, prefix##_GetCount, prefix##_GetItemByIndex, prefix##_CopyAllItems
