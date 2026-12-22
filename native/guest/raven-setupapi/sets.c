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

#ifndef CM_GETIDLIST_FILTER_CLASS
#define CM_GETIDLIST_FILTER_CLASS 0x200
#endif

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

static const GUID no_class;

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

BOOL WINAPI SetupDiDestroyDeviceInfoList(HDEVINFO handle)
{
	struct device_set *set = set_of(handle);
	if (!set)
		return FALSE;
	set->magic = 0;
	while (set->device_count)
		setup_free(set->devices[--set->device_count]);
	while (set->interface_count)
		setup_free(set->interfaces[--set->interface_count]);
	setup_free(set->devices);
	setup_free(set->interfaces);
	setup_free(set);
	return TRUE;
}

/* Both kinds of list are texts one after the other, up to an empty one. */
static void fill_devices(struct device_set *set, const WCHAR *filter, ULONG flags)
{
	ULONG size = 0;
	WCHAR *names = NULL;
	if (CM_Get_Device_ID_List_SizeW(&size, filter, flags) == CR_SUCCESS)
		names = setup_alloc(size * sizeof(WCHAR));
	if (names && CM_Get_Device_ID_ListW(filter, names, size, flags) == CR_SUCCESS)
		for (const WCHAR *name = names; *name; name += lstrlenW(name) + 1) {
			DEVINST node;
			/* The root itself is no device of a set. */
			if (CM_Locate_DevNodeW(&node, (WCHAR *)name, 0) == CR_SUCCESS && (filter || CompareStringOrdinal(name, 6, L"HTREE\\", 6, TRUE) != CSTR_EQUAL))
				add_device(set, node);
		}
	setup_free(names);
}

static void fill_interfaces(struct device_set *set, const GUID *guid, WCHAR *instance)
{
	ULONG size = 0;
	WCHAR *paths = NULL;
	if (CM_Get_Device_Interface_List_SizeW(&size, (GUID *)guid, instance, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) == CR_SUCCESS)
		paths = setup_alloc(size * sizeof(WCHAR));
	if (paths && CM_Get_Device_Interface_ListW((GUID *)guid, instance, paths, size, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) == CR_SUCCESS)
		for (const WCHAR *path = paths; *path; path += lstrlenW(path) + 1)
			add_interface(set, guid, path);
	setup_free(paths);
}

HDEVINFO WINAPI SetupDiGetClassDevsExW(const GUID *guid, PCWSTR enumerator, HWND parent, DWORD flags, HDEVINFO existing, PCWSTR machine, PVOID reserved)
{
	/* The classes of interfaces the devices here have. */
	static const GUID classes[] = {{0x4d1e55b2, 0xf16f, 0x11cf, {0x88, 0xcb, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30}}, {0x5b0405ca, 0x51a2, 0x4ce2, {0xa3, 0x82, 0xf1, 0xcd, 0x07, 0x86, 0x1d, 0x9c}},
		{0x53f56307, 0xb6bf, 0x11d0, {0x94, 0xf2, 0x00, 0xa0, 0xc9, 0x1e, 0xfb, 0x8b}}};
	struct device_set *set;
	WCHAR text[40];
	HDEVINFO handle;
	if (!guid && !(flags & DIGCF_ALLCLASSES)) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return INVALID_HANDLE_VALUE;
	}
	handle = existing && existing != INVALID_HANDLE_VALUE ? existing : SetupDiCreateDeviceInfoListExW(flags & (DIGCF_ALLCLASSES | DIGCF_DEVICEINTERFACE) ? NULL : guid, parent, machine, reserved);
	if (handle == INVALID_HANDLE_VALUE || !(set = set_of(handle)))
		return INVALID_HANDLE_VALUE;
	if (flags & DIGCF_DEVICEINTERFACE) {
		/* The enumerator is the name of one device here. */
		if (!(flags & DIGCF_ALLCLASSES))
			fill_interfaces(set, guid, (WCHAR *)enumerator);
		else
			for (DWORD index = 0; index < ARRAYSIZE(classes); ++index)
				fill_interfaces(set, &classes[index], (WCHAR *)enumerator);
	} else if (flags & DIGCF_ALLCLASSES) {
		fill_devices(set, enumerator, enumerator ? CM_GETIDLIST_FILTER_ENUMERATOR : CM_GETIDLIST_FILTER_NONE);
	} else {
		StringFromGUID2(guid, text, ARRAYSIZE(text));
		fill_devices(set, text, CM_GETIDLIST_FILTER_CLASS);
	}
	SetLastError(ERROR_SUCCESS);
	return handle;
}

HDEVINFO WINAPI SetupDiGetClassDevsExA(const GUID *guid, PCSTR enumerator, HWND parent, DWORD flags, HDEVINFO existing, PCSTR machine, PVOID reserved)
{
	WCHAR *wide = enumerator ? setup_to_wide(enumerator) : NULL;
	HDEVINFO handle = SetupDiGetClassDevsExW(guid, wide, parent, flags, existing, machine && *machine ? L"?" : NULL, reserved);
	const DWORD error = GetLastError();
	setup_free(wide);
	SetLastError(error);
	return handle;
}

HDEVINFO WINAPI SetupDiGetClassDevsW(const GUID *guid, PCWSTR enumerator, HWND parent, DWORD flags)
{
	return SetupDiGetClassDevsExW(guid, enumerator, parent, flags, NULL, NULL, NULL);
}

HDEVINFO WINAPI SetupDiGetClassDevsA(const GUID *guid, PCSTR enumerator, HWND parent, DWORD flags)
{
	return SetupDiGetClassDevsExA(guid, enumerator, parent, flags, NULL, NULL, NULL);
}

BOOL WINAPI SetupDiEnumDeviceInfo(HDEVINFO handle, DWORD index, PSP_DEVINFO_DATA data)
{
	struct device_set *set = set_of(handle);
	if (!set)
		return FALSE;
	if (!data)
		return fail(ERROR_INVALID_PARAMETER);
	return index < set->device_count ? give_device(set->devices[index], data) : fail(ERROR_NO_MORE_ITEMS);
}

BOOL WINAPI SetupDiEnumDeviceInterfaces(HDEVINFO handle, PSP_DEVINFO_DATA device, const GUID *guid, DWORD index, PSP_DEVICE_INTERFACE_DATA data)
{
	struct device_set *set = set_of(handle);
	if (!set)
		return FALSE;
	if (!guid || !data || (device && device->cbSize != sizeof *device))
		return fail(ERROR_INVALID_PARAMETER);
	for (DWORD at = 0; at < set->interface_count; ++at) {
		const struct interface_item *item = set->interfaces[at];
		if (IsEqualGUID(&item->guid, guid) && (!device || device->DevInst == item->node) && !index--)
			return give_interface(item, data);
	}
	return fail(ERROR_NO_MORE_ITEMS);
}

BOOL WINAPI SetupDiGetDeviceInfoListClass(HDEVINFO handle, LPGUID guid)
{
	struct device_set *set = set_of(handle);
	if (!set)
		return FALSE;
	if (IsEqualGUID(&set->class_guid, &no_class))
		return fail(ERROR_NO_ASSOCIATED_CLASS);
	*guid = set->class_guid;
	return TRUE;
}

static BOOL list_detail(HDEVINFO handle, void *detail, DWORD expected)
{
	struct device_set *set = set_of(handle);
	SP_DEVINFO_LIST_DETAIL_DATA_W *out = detail;
	if (!set)
		return FALSE;
	if (!out || out->cbSize != expected)
		return fail(ERROR_INVALID_USER_BUFFER);
	memset(out, 0, expected);
	out->cbSize = expected;
	out->ClassGuid = set->class_guid;
	return TRUE;
}

BOOL WINAPI SetupDiGetDeviceInfoListDetailW(HDEVINFO handle, PSP_DEVINFO_LIST_DETAIL_DATA_W detail)
{
	return list_detail(handle, detail, sizeof *detail);
}

BOOL WINAPI SetupDiGetDeviceInfoListDetailA(HDEVINFO handle, PSP_DEVINFO_LIST_DETAIL_DATA_A detail)
{
	return list_detail(handle, detail, sizeof *detail);
}

/* The path follows the size of the structure, which callers give as their compiler lays it out. */
static BOOL interface_detail(HDEVINFO handle, SP_DEVICE_INTERFACE_DATA *data, void *detail, DWORD fixed, DWORD size, DWORD *required, SP_DEVINFO_DATA *device, BOOL wide)
{
	struct device_set *set = set_of(handle);
	const struct interface_item *item = NULL;
	DWORD needed;
	if (!set)
		return FALSE;
	for (DWORD index = 0; data && index < set->interface_count; ++index)
		if ((ULONG_PTR)set->interfaces[index] == data->Reserved)
			item = set->interfaces[index];
	if (!item || (detail && *(DWORD *)detail != fixed) || (!detail && size))
		return fail(!item ? ERROR_INVALID_PARAMETER : ERROR_INVALID_USER_BUFFER);
	needed = sizeof(DWORD) + (lstrlenW(item->path) + 1) * (wide ? sizeof(WCHAR) : 1);
	/* A buffer is never smaller than the structure itself. */
	if (needed < fixed)
		needed = fixed;
	if (required)
		*required = needed;
	if (device && !give_device(item_of(set, item->node), device))
		return FALSE;
	if (size < needed)
		return fail(ERROR_INSUFFICIENT_BUFFER);
	if (wide)
		lstrcpyW(((SP_DEVICE_INTERFACE_DETAIL_DATA_W *)detail)->DevicePath, item->path);
	else
		WideCharToMultiByte(CP_ACP, 0, item->path, -1, ((SP_DEVICE_INTERFACE_DETAIL_DATA_A *)detail)->DevicePath, size - sizeof(DWORD), NULL, NULL);
	return TRUE;
}

BOOL WINAPI SetupDiGetDeviceInterfaceDetailW(HDEVINFO handle, PSP_DEVICE_INTERFACE_DATA data, PSP_DEVICE_INTERFACE_DETAIL_DATA_W detail, DWORD size, PDWORD required, PSP_DEVINFO_DATA device)
{
	return interface_detail(handle, data, detail, sizeof *detail, size, required, device, TRUE);
}

BOOL WINAPI SetupDiGetDeviceInterfaceDetailA(HDEVINFO handle, PSP_DEVICE_INTERFACE_DATA data, PSP_DEVICE_INTERFACE_DETAIL_DATA_A detail, DWORD size, PDWORD required, PSP_DEVINFO_DATA device)
{
	return interface_detail(handle, data, detail, sizeof *detail, size, required, device, FALSE);
}

BOOL WINAPI SetupDiGetDeviceInstanceIdW(HDEVINFO handle, PSP_DEVINFO_DATA data, PWSTR buffer, DWORD size, PDWORD required)
{
	const struct device_item *item = item_at(handle, data);
	WCHAR instance[MAX_DEVICE_ID_LEN];
	return item && finish(CM_Get_Device_IDW(item->node, instance, ARRAYSIZE(instance), 0)) && setup_give_wide(instance, buffer, size, required);
}

BOOL WINAPI SetupDiGetDeviceInstanceIdA(HDEVINFO handle, PSP_DEVINFO_DATA data, PSTR buffer, DWORD size, PDWORD required)
{
	WCHAR instance[MAX_DEVICE_ID_LEN];
	const BOOL result = SetupDiGetDeviceInstanceIdW(handle, data, instance, ARRAYSIZE(instance), NULL);
	return setup_wide_to_ansi_result(result, instance, buffer, size, required);
}

BOOL WINAPI SetupDiGetDeviceRegistryPropertyW(HDEVINFO handle, PSP_DEVINFO_DATA data, DWORD property, PDWORD type, PBYTE buffer, DWORD size, PDWORD required)
{
	const struct device_item *item = item_at(handle, data);
	CONFIGRET answer;
	/* The configuration manager counts the same properties from one. */
	if (!item)
		return FALSE;
	answer = CM_Get_DevNode_Registry_PropertyW(item->node, property + 1, type, size ? buffer : NULL, &size, 0);
	if (required)
		*required = size;
	return answer == CR_NO_SUCH_VALUE ? fail(ERROR_INVALID_DATA) : finish(answer);
}

BOOL WINAPI SetupDiGetDeviceRegistryPropertyA(HDEVINFO handle, PSP_DEVINFO_DATA data, DWORD property, PDWORD type, PBYTE buffer, DWORD size, PDWORD required)
{
	const struct device_item *item = item_at(handle, data);
	CONFIGRET answer;
	if (!item)
		return FALSE;
	answer = CM_Get_DevNode_Registry_PropertyA(item->node, property + 1, type, size ? buffer : NULL, &size, 0);
	if (required)
		*required = size;
	return answer == CR_NO_SUCH_VALUE ? fail(ERROR_INVALID_DATA) : finish(answer);
}

BOOL WINAPI SetupDiGetDevicePropertyW(HDEVINFO handle, PSP_DEVINFO_DATA data, const DEVPROPKEY *key, DEVPROPTYPE *type, PBYTE buffer, DWORD size, PDWORD required, DWORD flags)
{
	const struct device_item *item = item_at(handle, data);
	CONFIGRET answer;
	if (!item)
		return FALSE;
	if (flags || !key || !type || (!buffer && size))
		return fail(flags ? ERROR_INVALID_FLAGS : !key ? ERROR_INVALID_DATA : ERROR_INVALID_USER_BUFFER);
	answer = CM_Get_DevNode_PropertyW(item->node, key, type, size ? buffer : NULL, &size, 0);
	if (required)
		*required = size;
	return finish(answer);
}

BOOL WINAPI SetupDiGetDevicePropertyKeys(HDEVINFO handle, PSP_DEVINFO_DATA data, DEVPROPKEY *keys, DWORD count, PDWORD required, DWORD flags)
{
	const struct device_item *item = item_at(handle, data);
	CONFIGRET answer;
	if (!item)
		return FALSE;
	answer = CM_Get_DevNode_Property_Keys(item->node, keys, &count, 0);
	if (required)
		*required = count;
	return finish(answer);
}

BOOL WINAPI SetupDiGetDeviceInterfacePropertyW(HDEVINFO handle, PSP_DEVICE_INTERFACE_DATA data, const DEVPROPKEY *key, DEVPROPTYPE *type, PBYTE buffer, DWORD size, PDWORD required, DWORD flags)
{
	struct device_set *set = set_of(handle);
	CONFIGRET answer;
	if (!set)
		return FALSE;
	for (DWORD index = 0; data && index < set->interface_count; ++index)
		if ((ULONG_PTR)set->interfaces[index] == data->Reserved) {
			answer = CM_Get_Device_Interface_PropertyW(set->interfaces[index]->path, key, type, size ? buffer : NULL, &size, 0);
			if (required)
				*required = size;
			return finish(answer);
		}
	return fail(ERROR_INVALID_PARAMETER);
}

/* What the class key of a driver tells, written when the key is first opened. */
static void describe_driver(HKEY key, DEVINST node)
{
	static const struct {
		const WCHAR *name;
		const DEVPROPKEY *property;
	} values[] = {{L"DriverDesc", &DEVPKEY_Device_DriverDesc}, {L"DriverVersion", &DEVPKEY_Device_DriverVersion}, {L"ProviderName", &DEVPKEY_Device_DriverProvider}};
	WCHAR text[256];
	for (DWORD index = 0; index < ARRAYSIZE(values); ++index) {
		ULONG size = sizeof text;
		DEVPROPTYPE type;
		if (CM_Get_DevNode_PropertyW(node, values[index].property, &type, (BYTE *)text, &size, 0) == CR_SUCCESS)
			RegSetValueExW(key, values[index].name, 0, REG_SZ, (BYTE *)text, size);
	}
	RegSetValueExW(key, L"DriverDate", 0, REG_SZ, (const BYTE *)L"1-1-2025", 9 * sizeof(WCHAR));
}

HKEY WINAPI SetupDiOpenDevRegKey(HDEVINFO handle, PSP_DEVINFO_DATA data, DWORD scope, DWORD profile, DWORD kind, REGSAM access)
{
	const struct device_item *item = item_at(handle, data);
	WCHAR path[400], name[MAX_DEVICE_ID_LEN];
	ULONG size = sizeof name;
	DWORD made = 0;
	HKEY key;
	if (!item)
		return INVALID_HANDLE_VALUE;
	if (kind == DIREG_DRV && CM_Get_DevNode_Registry_PropertyW(item->node, CM_DRP_DRIVER, NULL, name, &size, 0) == CR_SUCCESS) {
		lstrcpyW(path, L"System\\CurrentControlSet\\Control\\Class\\");
		lstrcatW(path, name);
	} else if (kind == DIREG_DEV && CM_Get_Device_IDW(item->node, name, ARRAYSIZE(name), 0) == CR_SUCCESS) {
		lstrcpyW(path, L"System\\CurrentControlSet\\Enum\\");
		lstrcatW(path, name);
		lstrcatW(path, L"\\Device Parameters");
	} else {
		SetLastError(ERROR_INVALID_PARAMETER);
		return INVALID_HANDLE_VALUE;
	}
	if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, REG_OPTION_VOLATILE, KEY_ALL_ACCESS, NULL, &key, &made) != ERROR_SUCCESS) {
		SetLastError(ERROR_KEY_DOES_NOT_EXIST);
		return INVALID_HANDLE_VALUE;
	}
	if (kind == DIREG_DRV)
		describe_driver(key, item->node);
	return key;
}

BOOL WINAPI SetupDiOpenDeviceInfoW(HDEVINFO handle, PCWSTR instance, HWND parent, DWORD flags, PSP_DEVINFO_DATA data)
{
	struct device_set *set = set_of(handle);
	struct device_item *item;
	DEVINST node;
	if (!set)
		return FALSE;
	if (!instance || !finish(CM_Locate_DevNodeW(&node, (WCHAR *)instance, 0)) || !(item = add_device(set, node)))
		return instance ? FALSE : fail(ERROR_INVALID_PARAMETER);
	return !data || give_device(item, data);
}

BOOL WINAPI SetupDiOpenDeviceInfoA(HDEVINFO handle, PCSTR instance, HWND parent, DWORD flags, PSP_DEVINFO_DATA data)
{
	WCHAR wide[MAX_DEVICE_ID_LEN] = L"";
	if (!instance || !MultiByteToWideChar(CP_ACP, 0, instance, -1, wide, ARRAYSIZE(wide)))
		return fail(ERROR_INVALID_PARAMETER);
	return SetupDiOpenDeviceInfoW(handle, wide, parent, flags, data);
}

BOOL WINAPI SetupDiOpenDeviceInterfaceW(HDEVINFO handle, PCWSTR path, DWORD flags, PSP_DEVICE_INTERFACE_DATA data)
{
	struct device_set *set = set_of(handle);
	struct interface_item *item;
	GUID guid;
	ULONG size = sizeof guid;
	DEVPROPTYPE type;
	if (!set)
		return FALSE;
	if (!path || !finish(CM_Get_Device_Interface_PropertyW(path, &DEVPKEY_DeviceInterface_ClassGuid, &type, (BYTE *)&guid, &size, 0)) || !(item = add_interface(set, &guid, path)))
		return path ? FALSE : fail(ERROR_INVALID_PARAMETER);
	return !data || give_interface(item, data);
}

BOOL WINAPI SetupDiOpenDeviceInterfaceA(HDEVINFO handle, PCSTR path, DWORD flags, PSP_DEVICE_INTERFACE_DATA data)
{
	WCHAR *wide = path ? setup_to_wide(path) : NULL;
	const BOOL opened = SetupDiOpenDeviceInterfaceW(handle, wide, flags, data);
	const DWORD error = GetLastError();
	setup_free(wide);
	SetLastError(error);
	return opened;
}

BOOL WINAPI SetupDiDeleteDeviceInfo(HDEVINFO handle, PSP_DEVINFO_DATA data)
{
	struct device_item *item = item_at(handle, data);
	struct device_set *set = handle;
	DWORD index = 0;
	if (!item)
		return FALSE;
	while (set->devices[index] != item)
		++index;
	memmove(&set->devices[index], &set->devices[index + 1], (--set->device_count - index) * sizeof *set->devices);
	setup_free(item);
	return TRUE;
}

BOOL WINAPI SetupDiDeleteDeviceInterfaceData(HDEVINFO handle, PSP_DEVICE_INTERFACE_DATA data)
{
	struct device_set *set = set_of(handle);
	if (!set)
		return FALSE;
	for (DWORD index = 0; data && index < set->interface_count; ++index)
		if ((ULONG_PTR)set->interfaces[index] == data->Reserved) {
			setup_free(set->interfaces[index]);
			memmove(&set->interfaces[index], &set->interfaces[index + 1], (--set->interface_count - index) * sizeof *set->interfaces);
			return TRUE;
		}
	return fail(ERROR_INVALID_PARAMETER);
}

BOOL WINAPI SetupDiGetDeviceInstallParamsW(HDEVINFO handle, PSP_DEVINFO_DATA data, PSP_DEVINSTALL_PARAMS_W parameters)
{
	const struct device_item *item = item_at(handle, data);
	if (!item)
		return FALSE;
	if (!parameters || parameters->cbSize != sizeof *parameters)
		return fail(ERROR_INVALID_USER_BUFFER);
	*parameters = item->install;
	return TRUE;
}

BOOL WINAPI SetupDiGetDeviceInstallParamsA(HDEVINFO handle, PSP_DEVINFO_DATA data, PSP_DEVINSTALL_PARAMS_A parameters)
{
	if (!item_at(handle, data))
		return FALSE;
	if (!parameters || parameters->cbSize != sizeof *parameters)
		return fail(ERROR_INVALID_USER_BUFFER);
	memset(parameters, 0, sizeof *parameters);
	parameters->cbSize = sizeof *parameters;
	return TRUE;
}
