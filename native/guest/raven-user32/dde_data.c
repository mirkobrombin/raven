/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "dde_private.h"

static struct data *every_data;

struct data *dde_find_data(HDDEDATA handle)
{
	struct data *data;
	EnterCriticalSection(&dde_lock);
	for (data = every_data; data && data != (struct data *)handle; data = data->next)
		;
	LeaveCriticalSection(&dde_lock);
	return data;
}

struct data *dde_make_data(DWORD instance, const void *bytes, DWORD size, DWORD offset, HSZ item, UINT format, UINT flags)
{
	struct data *data = dde_allocate(sizeof *data);
	if (!data)
		return NULL;
	data->size = size + offset;
	data->bytes = dde_allocate(data->size + 1);
	if (!data->bytes) {
		dde_free(data);
		return NULL;
	}
	if (bytes)
		CopyMemory(data->bytes + offset, bytes, size);
	data->instance = instance;
	data->item = item;
	data->format = format;
	data->flags = flags;
	EnterCriticalSection(&dde_lock);
	data->next = every_data;
	every_data = data;
	LeaveCriticalSection(&dde_lock);
	return data;
}

void dde_drop_data(struct data *data)
{
	struct data **at;
	if (!data)
		return;
	EnterCriticalSection(&dde_lock);
	for (at = &every_data; *at && *at != data; at = &(*at)->next)
		;
	if (*at)
		*at = data->next;
	LeaveCriticalSection(&dde_lock);
	dde_free(data->bytes);
	dde_free(data);
}

void dde_took_data(HDDEDATA handle)
{
	struct data *data = dde_find_data(handle);
	if (data && !(data->flags & HDATA_APPOWNED))
		dde_drop_data(data);
}

static void fail(DWORD id, UINT error)
{
	struct instance *instance = dde_instance(id);
	if (instance)
		instance->error = error;
}

HDDEDATA WINAPI DdeCreateDataHandle(DWORD id, LPBYTE source, DWORD size, DWORD offset, HSZ item, UINT format, UINT flags)
{
	struct data *data;
	if (!dde_instance(id))
		return NULL;
	if (flags & ~HDATA_APPOWNED || size + offset < size) {
		fail(id, DMLERR_INVALIDPARAMETER);
		return NULL;
	}
	data = dde_make_data(id, source, size, offset, item, format, flags);
	if (!data)
		fail(id, DMLERR_MEMORY_ERROR);
	return (HDDEDATA)data;
}

HDDEDATA WINAPI DdeAddData(HDDEDATA handle, LPBYTE source, DWORD size, DWORD offset)
{
	struct data *data = dde_find_data(handle);
	if (!data)
		return NULL;
	if (data->received || size + offset < size) {
		fail(data->instance, DMLERR_INVALIDPARAMETER);
		return NULL;
	}
	if (size + offset > data->size) {
		BYTE *grown = dde_allocate(size + offset + 1);
		if (!grown) {
			fail(data->instance, DMLERR_MEMORY_ERROR);
			return NULL;
		}
		CopyMemory(grown, data->bytes, data->size);
		dde_free(data->bytes);
		data->bytes = grown;
		data->size = size + offset;
	}
	if (source)
		CopyMemory(data->bytes + offset, source, size);
	return handle;
}

DWORD WINAPI DdeGetData(HDDEDATA handle, LPBYTE target, DWORD room, DWORD offset)
{
	const struct data *data = dde_find_data(handle);
	DWORD left;
	if (!data)
		return 0;
	if (!target)
		return data->size;
	if (offset >= data->size) {
		fail(data->instance, DMLERR_INVALIDPARAMETER);
		return 0;
	}
	left = data->size - offset;
	if (left > room)
		left = room;
	CopyMemory(target, data->bytes + offset, left);
	return left;
}

LPBYTE WINAPI DdeAccessData(HDDEDATA handle, LPDWORD size)
{
	const struct data *data = dde_find_data(handle);
	if (!data)
		return NULL;
	if (size)
		*size = data->size;
	return data->bytes;
}

BOOL WINAPI DdeUnaccessData(HDDEDATA handle) { return dde_find_data(handle) != NULL; }

BOOL WINAPI DdeFreeDataHandle(HDDEDATA handle)
{
	struct data *data = dde_find_data(handle);
	if (!data)
		return FALSE;
	dde_drop_data(data);
	return TRUE;
}
