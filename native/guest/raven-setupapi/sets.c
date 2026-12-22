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

static BOOL give_interface(const struct interface_item *item, SP_DEVICE_INTERFACE_DATA *data)
{
	if (data->cbSize != sizeof *data)
		return fail(ERROR_INVALID_USER_BUFFER);
	data->InterfaceClassGuid = item->guid;
	data->Flags = SPINT_ACTIVE;
	data->Reserved = (ULONG_PTR)item;
	return TRUE;
}

/* A list grows one place at a time: a computer has tens of devices. */
static BOOL append(void ***list, DWORD *count, void *item)
{
	void **larger = item ? (*list ? setup_realloc(*list, (*count + 1) * sizeof(void *)) : setup_alloc(sizeof(void *))) : NULL;
	if (!larger) {
		setup_free(item);
		return fail(ERROR_NOT_ENOUGH_MEMORY);
	}
	*list = larger;
	larger[(*count)++] = item;
	return TRUE;
}

static struct device_item *add_device(struct device_set *set, DEVINST node)
{
	struct device_item *item = item_of(set, node);
	DEVPROPTYPE type;
	ULONG size = sizeof(GUID);
	if (item)
		return item;
	item = setup_alloc(sizeof *item);
	if (item) {
		item->node = node;
		item->install.cbSize = sizeof item->install;
		CM_Get_DevNode_PropertyW(node, &DEVPKEY_Device_ClassGuid, &type, (BYTE *)&item->class_guid, &size, 0);
	}
	return append((void ***)&set->devices, &set->device_count, item) ? item : NULL;
}

static struct interface_item *add_interface(struct device_set *set, const GUID *guid, const WCHAR *path)
{
	WCHAR instance[MAX_DEVICE_ID_LEN];
	ULONG size = sizeof instance;
	DEVPROPTYPE type;
	DEVINST node;
	struct interface_item *item;
	for (DWORD index = 0; index < set->interface_count; ++index)
		if (!lstrcmpiW(set->interfaces[index]->path, path))
			return set->interfaces[index];
	if (!finish(CM_Get_Device_Interface_PropertyW(path, &DEVPKEY_Device_InstanceId, &type, (BYTE *)instance, &size, 0)) || !finish(CM_Locate_DevNodeW(&node, instance, 0)) || !add_device(set, node))
		return NULL;
	size = lstrlenW(path) + 1;
	item = setup_alloc(sizeof *item + size * sizeof(WCHAR));
	if (item) {
		item->node = node;
		item->guid = *guid;
		memcpy(item->path, path, size * sizeof(WCHAR));
	}
	return append((void ***)&set->interfaces, &set->interface_count, item) ? item : NULL;
}

HDEVINFO WINAPI SetupDiCreateDeviceInfoListExW(const GUID *guid, HWND parent, PCWSTR machine, PVOID reserved)
{
	struct device_set *set;
	if (machine && *machine) {
		SetLastError(ERROR_INVALID_MACHINENAME);
		return INVALID_HANDLE_VALUE;
	}
	set = setup_alloc(sizeof *set);
	if (!set) {
		SetLastError(ERROR_NOT_ENOUGH_MEMORY);
		return INVALID_HANDLE_VALUE;
	}
	set->magic = SET_MAGIC;
	if (guid)
		set->class_guid = *guid;
	return set;
}

HDEVINFO WINAPI SetupDiCreateDeviceInfoListExA(const GUID *guid, HWND parent, PCSTR machine, PVOID reserved)
{
	return SetupDiCreateDeviceInfoListExW(guid, parent, machine && *machine ? L"?" : NULL, reserved);
}

HDEVINFO WINAPI SetupDiCreateDeviceInfoList(const GUID *guid, HWND parent)
{
	return SetupDiCreateDeviceInfoListExW(guid, parent, NULL, NULL);
}
