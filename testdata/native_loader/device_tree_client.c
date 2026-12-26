/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The devices of the computer through the configuration manager and the setup API, which tell of the same ones, whatever the computer has.
 * The exit code names the first check that failed. */
#define WIN32_LEAN_AND_MEAN
#define INITGUID
#include <windows.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <devpkey.h>

/* There is no C library here, and comparing two GUIDs calls for this one. */
int memcmp(const void *left, const void *right, size_t size)
{
	const unsigned char *a = left, *b = right;
	for (; size; --size, ++a, ++b)
		if (*a != *b)
			return *a - *b;
	return 0;
}

static const GUID display_class = {0x4d36e968, 0xe325, 0x11ce, {0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18}};
static const GUID disk_interface = {0x53f56307, 0xb6bf, 0x11d0, {0x94, 0xf2, 0x00, 0xa0, 0xc9, 0x1e, 0xfb, 0x8b}};
static WCHAR names[32768], text[1024], other[1024];

static int check_tree(DWORD *count)
{
	DEVINST root, child, parent, node;
	ULONG size = 0, status = 0, problem = 1;
	if (CM_Locate_DevNodeW(&root, NULL, 0) != CR_SUCCESS || CM_Get_Device_IDW(root, text, 1024, 0) != CR_SUCCESS || lstrcmpW(text, L"HTREE\\ROOT\\0"))
		return 10;
	if (CM_Get_Parent(&parent, root, 0) != CR_NO_SUCH_DEVNODE || CM_Get_Depth(&size, root, 0) != CR_SUCCESS || size)
		return 11;
	if (CM_Locate_DevNodeW(&node, (WCHAR *)L"PCI\\NOTHING\\0", 0) != CR_NO_SUCH_DEVNODE)
		return 12;
	if (CM_Get_Device_ID_List_SizeW(&size, NULL, 0) != CR_SUCCESS || size > 32768 || CM_Get_Device_ID_ListW(NULL, names, size, 0) != CR_SUCCESS || CM_Get_Device_ID_ListW(NULL, names, 3, 0) != CR_BUFFER_SMALL)
		return 13;
	*count = 0;
	for (const WCHAR *name = names; *name; name += lstrlenW(name) + 1, ++*count)
		if (CM_Locate_DevNodeW(&node, (WCHAR *)name, 0) != CR_SUCCESS || CM_Get_Device_IDW(node, text, 1024, 0) != CR_SUCCESS || lstrcmpW(text, name) || CM_Get_DevNode_Status(&status, &problem, node, 0) != CR_SUCCESS || problem)
			return 14;
	/* The children of the root are all the others. */
	size = 1;
	if (CM_Get_Child(&child, root, 0) == CR_SUCCESS)
		do {
			if (CM_Get_Parent(&parent, child, 0) != CR_SUCCESS || parent != root)
				return 15;
			++size;
		} while (CM_Get_Sibling(&child, child, 0) == CR_SUCCESS);
	return size == *count ? 0 : 16;
}

static int check_sets(DWORD count)
{
	SP_DEVINFO_DATA device = {sizeof device};
	HDEVINFO set = SetupDiGetClassDevsW(NULL, NULL, NULL, DIGCF_ALLCLASSES | DIGCF_PRESENT);
	DWORD index, size, type, found = 0;
	DEVPROPTYPE kind;
	if (set == INVALID_HANDLE_VALUE)
		return 20;
	for (index = 0; SetupDiEnumDeviceInfo(set, index, &device); ++index) {
		if (!SetupDiGetDeviceInstanceIdW(set, &device, text, 1024, &size) || size != (DWORD)lstrlenW(text) + 1)
			return 21;
		if (!SetupDiGetDevicePropertyW(set, &device, &DEVPKEY_Device_InstanceId, &kind, (BYTE *)other, sizeof other, &size, 0) || kind != DEVPROP_TYPE_STRING || lstrcmpW(text, other))
			return 22;
		if (!SetupDiGetDeviceRegistryPropertyW(set, &device, SPDRP_HARDWAREID, &type, (BYTE *)other, sizeof other, &size) || type != REG_MULTI_SZ || !other[0] || other[size / 2 - 1] || other[size / 2 - 2])
			return 23;
		if (SetupDiGetDeviceRegistryPropertyW(set, &device, SPDRP_DEVICEDESC, NULL, NULL, 0, &size) || GetLastError() != ERROR_INSUFFICIENT_BUFFER || size < 4)
			return 24;
		if (!SetupDiGetDeviceRegistryPropertyW(set, &device, SPDRP_CLASSGUID, &type, (BYTE *)other, sizeof other, &size) || type != REG_SZ || other[0] != L'{')
			return 25;
	}
	if (GetLastError() != ERROR_NO_MORE_ITEMS || index + 1 != count || !SetupDiDestroyDeviceInfoList(set))
		return 26;
	set = SetupDiGetClassDevsW(&display_class, NULL, NULL, DIGCF_PRESENT);
	for (index = 0; SetupDiEnumDeviceInfo(set, index, &device); ++index, ++found) {
		HKEY key;
		if (!IsEqualGUID(&device.ClassGuid, &display_class) || !SetupDiGetDevicePropertyW(set, &device, &DEVPKEY_Device_DriverVersion, &kind, (BYTE *)other, sizeof other, &size, 0))
			return 27;
		key = SetupDiOpenDevRegKey(set, &device, DICS_FLAG_GLOBAL, 0, DIREG_DRV, KEY_READ);
		size = sizeof text;
		if (key == INVALID_HANDLE_VALUE || RegQueryValueExW(key, L"DriverVersion", NULL, &type, (BYTE *)text, &size) || lstrcmpW(text, other) || RegCloseKey(key))
			return 28;
	}
	return SetupDiDestroyDeviceInfoList(set) && !SetupDiEnumDeviceInfo(NULL, 0, &device) && GetLastError() == ERROR_INVALID_HANDLE ? 0 : 29;
}

static int check_interfaces(void)
{
	static BYTE buffer[2048];
	SP_DEVICE_INTERFACE_DETAIL_DATA_W *detail = (void *)buffer;
	SP_DEVICE_INTERFACE_DATA place = {sizeof place};
	SP_DEVINFO_DATA device = {sizeof device};
	HDEVINFO set = SetupDiGetClassDevsW(&disk_interface, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
	ULONG size = 0, listed = 0;
	DWORD index, needed;
	if (CM_Get_Device_Interface_List_SizeW(&size, (GUID *)&disk_interface, NULL, 0) != CR_SUCCESS || CM_Get_Device_Interface_ListW((GUID *)&disk_interface, NULL, names, 32768, 0) != CR_SUCCESS)
		return 30;
	for (const WCHAR *name = names; *name; name += lstrlenW(name) + 1)
		++listed;
	for (index = 0; SetupDiEnumDeviceInterfaces(set, NULL, &disk_interface, index, &place); ++index) {
		if (SetupDiGetDeviceInterfaceDetailW(set, &place, NULL, 0, &needed, NULL) || GetLastError() != ERROR_INSUFFICIENT_BUFFER || needed > sizeof buffer)
			return 31;
		detail->cbSize = sizeof *detail;
		if (!SetupDiGetDeviceInterfaceDetailW(set, &place, detail, needed, NULL, &device) || detail->DevicePath[0] != L'\\' || detail->DevicePath[2] != L'?' || !device.DevInst)
			return 32;
	}
	return index == listed && SetupDiDestroyDeviceInfoList(set) ? 0 : 33;
}

static int check_display(void)
{
	DISPLAY_DEVICEW adapter = {sizeof adapter};
	SP_DEVINFO_DATA device = {sizeof device};
	HDEVINFO set = SetupDiGetClassDevsW(&display_class, NULL, NULL, DIGCF_PRESENT);
	DWORD type;
	/* Without an adapter the program sees Raven's own. */
	if (!EnumDisplayDevicesW(NULL, 0, &adapter, 0) || !(adapter.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) || !adapter.DeviceID[0])
		return 40;
	if (SetupDiEnumDeviceInfo(set, 0, &device) && (!SetupDiGetDeviceRegistryPropertyW(set, &device, SPDRP_HARDWAREID, &type, (BYTE *)other, sizeof other, NULL) || lstrcmpW(other, adapter.DeviceID)))
		return 41;
	return SetupDiDestroyDeviceInfoList(set) ? 0 : 42;
}

/* The API set of these calls leads to cfgmgr32.dll. */
static int check_api_set(void)
{
	typedef DWORD (WINAPI *map_error)(CONFIGRET, DWORD);
	const HMODULE set = LoadLibraryA("api-ms-win-devices-config-l1-1-1.dll");
	const map_error map = set ? (map_error)GetProcAddress(set, "CM_MapCrToWin32Err") : NULL;
	return map && GetProcAddress(set, "CM_Get_DevNode_PropertyW") && map(CR_BUFFER_SMALL, 7) == ERROR_INSUFFICIENT_BUFFER ? 0 : 50;
}

int raven_entry(void)
{
	DWORD count = 0;
	int failed;
	(void)((failed = check_tree(&count)) || (failed = check_sets(count)) || (failed = check_interfaces()) || (failed = check_display()) || (failed = check_api_set()));
	return failed;
}
