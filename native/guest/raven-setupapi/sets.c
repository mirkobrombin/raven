/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven setup API: sets of devices and of their interfaces, filled from the configuration manager. */
#define INITGUID
#include "setup.h"
#include <cfgmgr32.h>
#include <devpkey.h>
#include <objbase.h>
#include <string.h>

#define SET_MAGIC 0x56444652

struct device_item {
	DEVINST node;
	GUID class_guid;
	SP_DEVINSTALL_PARAMS_W install;
};

struct interface_item {
	DEVINST node;
	GUID guid;
	WCHAR path[1];
};

struct device_set {
	DWORD magic;
	GUID class_guid;
	struct device_item **devices;
	struct interface_item **interfaces;
	DWORD device_count, interface_count;
};

static BOOL fail(DWORD error)
{
	SetLastError(error);
	return FALSE;
}

/* The errors of the setup API for the answers of the configuration manager. */
static BOOL finish(CONFIGRET answer)
{
	switch (answer) {
	case CR_SUCCESS: return TRUE;
	case CR_BUFFER_SMALL: return fail(ERROR_INSUFFICIENT_BUFFER);
	case CR_NO_SUCH_VALUE: return fail(ERROR_NOT_FOUND);
	case CR_NO_SUCH_DEVNODE: return fail(ERROR_NO_SUCH_DEVINST);
	case CR_NO_SUCH_DEVICE_INTERFACE: return fail(ERROR_NO_SUCH_DEVICE_INTERFACE);
	default: return fail(ERROR_INVALID_PARAMETER);
	}
}

static struct device_set *set_of(HDEVINFO handle)
{
	struct device_set *set = handle;
	if (!handle || handle == INVALID_HANDLE_VALUE || set->magic != SET_MAGIC) {
		SetLastError(ERROR_INVALID_HANDLE);
		return NULL;
	}
	return set;
}

static struct device_item *item_of(struct device_set *set, DEVINST node)
{
	for (DWORD index = 0; index < set->device_count; ++index)
		if (set->devices[index]->node == node)
			return set->devices[index];
	return NULL;
}

/* The device a caller's record names, or NULL with the error set. */
static struct device_item *item_at(HDEVINFO handle, const SP_DEVINFO_DATA *data)
{
	struct device_set *set = set_of(handle);
	struct device_item *item;
	if (!set)
		return NULL;
	item = data && data->cbSize == sizeof *data ? item_of(set, data->DevInst) : NULL;
	if (!item)
		SetLastError(ERROR_INVALID_PARAMETER);
	return item;
}

static BOOL give_device(const struct device_item *item, SP_DEVINFO_DATA *data)
{
	if (data->cbSize != sizeof *data)
		return fail(ERROR_INVALID_USER_BUFFER);
	data->ClassGuid = item->class_guid;
	data->DevInst = item->node;
	data->Reserved = 0;
	return TRUE;
}
