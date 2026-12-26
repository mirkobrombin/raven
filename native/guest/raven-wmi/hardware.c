/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven management instrumentation component: what the machine is made of beside its processor, board and display adapter. The memory and the
 * case come from the firmware's tables, whose layout is in the SMBIOS specification; a machine that keeps them to itself (Linux shows them to
 * the administrator only) is told of by what the system says instead. */
#include "wmi.h"
#include <mmsystem.h>
#include <setupapi.h>

static const class_property memory[] = {
	{L"BankLabel", CIM_STRING}, {L"Capacity", CIM_UINT64}, {L"Caption", CIM_STRING}, {L"ConfiguredClockSpeed", CIM_UINT32}, {L"DataWidth", CIM_UINT16},
	{L"Description", CIM_STRING}, {L"DeviceLocator", CIM_STRING}, {L"FormFactor", CIM_UINT16}, {L"Manufacturer", CIM_STRING}, {L"MemoryType", CIM_UINT16},
	{L"Name", CIM_STRING}, {L"PartNumber", CIM_STRING}, {L"SerialNumber", CIM_STRING}, {L"SMBIOSMemoryType", CIM_UINT32}, {L"Speed", CIM_UINT32},
	{L"Tag", CIM_STRING, TRUE}, {L"TotalWidth", CIM_UINT16}, {L"TypeDetail", CIM_UINT16},
};
static const class_property memory_array[] = {
	{L"Caption", CIM_STRING}, {L"Location", CIM_UINT16}, {L"MaxCapacity", CIM_UINT32}, {L"MaxCapacityEx", CIM_UINT64}, {L"MemoryDevices", CIM_UINT16},
	{L"MemoryErrorCorrection", CIM_UINT16}, {L"Name", CIM_STRING}, {L"Tag", CIM_STRING, TRUE}, {L"Use", CIM_UINT16},
};
static const class_property enclosure[] = {
	{L"Caption", CIM_STRING}, {L"ChassisTypes", CIM_UINT16 | CIM_FLAG_ARRAY}, {L"Description", CIM_STRING}, {L"LockPresent", CIM_BOOLEAN}, {L"Manufacturer", CIM_STRING},
	{L"Name", CIM_STRING}, {L"SerialNumber", CIM_STRING}, {L"SMBIOSAssetTag", CIM_STRING}, {L"Tag", CIM_STRING, TRUE}, {L"Version", CIM_STRING},
};
static const class_property product[] = {
	{L"Caption", CIM_STRING}, {L"Description", CIM_STRING}, {L"IdentifyingNumber", CIM_STRING, TRUE}, {L"Name", CIM_STRING, TRUE}, {L"SKUNumber", CIM_STRING},
	{L"UUID", CIM_STRING}, {L"Vendor", CIM_STRING}, {L"Version", CIM_STRING, TRUE},
};
static const class_property cache[] = {
	{L"Associativity", CIM_UINT16}, {L"BlockSize", CIM_UINT64}, {L"CacheType", CIM_UINT16}, {L"DeviceID", CIM_STRING, TRUE}, {L"InstalledSize", CIM_UINT32},
	{L"Level", CIM_UINT16}, {L"LineSize", CIM_UINT32}, {L"MaxCacheSize", CIM_UINT32}, {L"Name", CIM_STRING}, {L"NumberOfBlocks", CIM_UINT64}, {L"Purpose", CIM_STRING},
	{L"Status", CIM_STRING},
};
static const class_property sound[] = {
	{L"Availability", CIM_UINT16}, {L"Caption", CIM_STRING}, {L"Description", CIM_STRING}, {L"DeviceID", CIM_STRING, TRUE}, {L"Manufacturer", CIM_STRING},
	{L"Name", CIM_STRING}, {L"PNPDeviceID", CIM_STRING}, {L"ProductName", CIM_STRING}, {L"Status", CIM_STRING}, {L"StatusInfo", CIM_UINT16},
};
static const class_property monitor[] = {
	{L"Availability", CIM_UINT16}, {L"Caption", CIM_STRING}, {L"Description", CIM_STRING}, {L"DeviceID", CIM_STRING, TRUE}, {L"MonitorManufacturer", CIM_STRING},
	{L"MonitorType", CIM_STRING}, {L"Name", CIM_STRING}, {L"PixelsPerXLogicalInch", CIM_UINT32}, {L"PixelsPerYLogicalInch", CIM_UINT32}, {L"PNPDeviceID", CIM_STRING},
	{L"ScreenHeight", CIM_UINT32}, {L"ScreenWidth", CIM_UINT32}, {L"Status", CIM_STRING},
};
static const class_property controller[] = {
	{L"BitsPerPixel", CIM_UINT32}, {L"Caption", CIM_STRING}, {L"Description", CIM_STRING}, {L"HorizontalResolution", CIM_UINT32}, {L"Name", CIM_STRING, TRUE},
	{L"RefreshRate", CIM_UINT32}, {L"VerticalResolution", CIM_UINT32}, {L"VideoMode", CIM_STRING},
};
static const class_property entity[] = {
	{L"Caption", CIM_STRING}, {L"ClassGuid", CIM_STRING}, {L"CompatibleID", CIM_STRING | CIM_FLAG_ARRAY}, {L"ConfigManagerErrorCode", CIM_UINT32},
	{L"Description", CIM_STRING}, {L"DeviceID", CIM_STRING, TRUE}, {L"HardwareID", CIM_STRING | CIM_FLAG_ARRAY}, {L"Manufacturer", CIM_STRING}, {L"Name", CIM_STRING},
	{L"PNPClass", CIM_STRING}, {L"PNPDeviceID", CIM_STRING}, {L"Present", CIM_BOOLEAN}, {L"Service", CIM_STRING}, {L"Status", CIM_STRING},
};
static const class_property keyboard[] = {
	{L"Caption", CIM_STRING}, {L"Description", CIM_STRING}, {L"DeviceID", CIM_STRING, TRUE}, {L"Layout", CIM_STRING}, {L"Name", CIM_STRING},
	{L"NumberOfFunctionKeys", CIM_UINT16}, {L"PNPDeviceID", CIM_STRING}, {L"Status", CIM_STRING},
};
static const class_property pointer[] = {
	{L"Caption", CIM_STRING}, {L"Description", CIM_STRING}, {L"DeviceID", CIM_STRING, TRUE}, {L"HardwareType", CIM_STRING}, {L"Manufacturer", CIM_STRING},
	{L"Name", CIM_STRING}, {L"NumberOfButtons", CIM_UINT8}, {L"PNPDeviceID", CIM_STRING}, {L"PointingType", CIM_UINT16}, {L"Status", CIM_STRING},
};
static const class_property battery[] = {
	{L"Availability", CIM_UINT16}, {L"BatteryStatus", CIM_UINT16}, {L"Caption", CIM_STRING}, {L"Chemistry", CIM_UINT16}, {L"Description", CIM_STRING},
	{L"DeviceID", CIM_STRING, TRUE}, {L"EstimatedChargeRemaining", CIM_UINT16}, {L"EstimatedRunTime", CIM_UINT32}, {L"Name", CIM_STRING}, {L"Status", CIM_STRING},
};
static const class_property firmware[] = {
	{L"Active", CIM_BOOLEAN}, {L"DmiRevision", CIM_UINT8}, {L"InstanceName", CIM_STRING, TRUE}, {L"Size", CIM_UINT32}, {L"SMBiosData", CIM_UINT8 | CIM_FLAG_ARRAY},
	{L"SmbiosMajorVersion", CIM_UINT8}, {L"SmbiosMinorVersion", CIM_UINT8}, {L"Used20CallingMethod", CIM_BOOLEAN},
};

/* A number of a structure, zero past the end of its formatted part, which grew with every version of the specification. */
static DWORD field(const BYTE *structure, DWORD offset, DWORD size)
{
	DWORD value = 0;
	if (structure && offset + size <= structure[1])
		for (DWORD i = 0; i < size; i++)
			value |= (DWORD)structure[offset + i] << 8 * i;
	return value;
}

static void put_string(class_object *object, const WCHAR *name, const firmware_tables *tables, const BYTE *structure, const BYTE *strings, DWORD offset)
{
	WCHAR text[128] = L"";
	firmware_string(tables, structure, strings, offset, text, ARRAYSIZE(text));
	if (text[0])
		put_text(object, name, text);
}

/* What every device of a class is called, and that it works. */
static void put_names(class_object *object, const WCHAR *name)
{
	put_text(object, L"Name", name);
	put_text(object, L"Caption", name);
	put_text(object, L"Description", name);
}

static ULONGLONG installed_memory(void)
{
	MEMORYSTATUSEX status = {sizeof status};
	ULONGLONG kilobytes;
	if (GetPhysicallyInstalledSystemMemory(&kilobytes))
		return kilobytes * 1024;
	return GlobalMemoryStatusEx(&status) ? status.ullTotalPhys : 0;
}

static void put_module(class_object *object, ULONG number, ULONGLONG size)
{
	WCHAR tag[48];
	wsprintfW(tag, L"Physical Memory %u", number);
	put_names(object, L"Physical Memory");
	put_text(object, L"Tag", tag);
	put_number(object, L"Capacity", size);
}

static void fill_memory(const class_schema *schema, instance_list *list)
{
	firmware_tables tables;
	const BYTE *strings, *at = NULL;
	ULONG number = 0;
	class_object *object;
	read_firmware(&tables);
	while ((at = firmware_next(&tables, at, 17, &strings))) {
		/* The size is in megabytes, or in kilobytes with its highest bit set; the largest number points to the longer field. */
		const DWORD small = field(at, 0x0c, 2);
		const ULONGLONG size = small == 0x7fff ? (ULONGLONG)(field(at, 0x1c, 4) & 0x7fffffff) << 20 : small & 0x8000 ? (small & 0x7fff) << 10 : (ULONGLONG)small << 20;
		if (!small || small == 0xffff || !(object = make_object(schema, TRUE)))
			continue;
		put_module(object, number++, size);
		put_string(object, L"DeviceLocator", &tables, at, strings, 0x10);
		put_string(object, L"BankLabel", &tables, at, strings, 0x11);
		put_string(object, L"Manufacturer", &tables, at, strings, 0x17);
		put_string(object, L"SerialNumber", &tables, at, strings, 0x18);
		put_string(object, L"PartNumber", &tables, at, strings, 0x1a);
		put_number(object, L"TotalWidth", field(at, 0x08, 2));
		put_number(object, L"DataWidth", field(at, 0x0a, 2));
		put_number(object, L"FormFactor", field(at, 0x0e, 1) == 9 ? 8 : field(at, 0x0e, 1) == 13 ? 12 : 0);
		put_number(object, L"SMBIOSMemoryType", field(at, 0x12, 1));
		put_number(object, L"MemoryType", field(at, 0x12, 1) == 0x18 ? 24 : 0);
		put_number(object, L"TypeDetail", field(at, 0x13, 2));
		put_number(object, L"Speed", field(at, 0x15, 2));
		put_number(object, L"ConfiguredClockSpeed", field(at, 0x20, 2));
		add_instance(list, object);
	}
	wmi_free(tables.raw);
	if (!number && (object = make_object(schema, TRUE))) {
		put_module(object, 0, installed_memory());
		put_text(object, L"DeviceLocator", L"DIMM 0");
		put_text(object, L"BankLabel", L"BANK 0");
		put_number(object, L"FormFactor", 8);
		put_number(object, L"DataWidth", 64);
		put_number(object, L"TotalWidth", 64);
		add_instance(list, object);
	}
}

static void fill_memory_array(const class_schema *schema, instance_list *list)
{
	firmware_tables tables;
	const BYTE *strings, *found;
	class_object *object = make_object(schema, TRUE);
	if (!object)
		return;
	read_firmware(&tables);
	found = firmware_structure(&tables, 16, &strings);
	const ULONGLONG kilobytes = found && field(found, 0x07, 4) != 0x80000000 ? field(found, 0x07, 4) : installed_memory() / 1024;
	put_text(object, L"Tag", L"Physical Memory Array 0");
	put_text(object, L"Name", L"Physical Memory Array");
	put_text(object, L"Caption", L"Physical Memory Array");
	put_number(object, L"Use", 3);
	put_number(object, L"Location", 3);
	put_number(object, L"MemoryErrorCorrection", found ? field(found, 0x06, 1) : 3);
	put_number(object, L"MemoryDevices", found ? field(found, 0x0d, 2) : 1);
	put_number(object, L"MaxCapacity", kilobytes > 0xffffffff ? 0 : kilobytes);
	put_number(object, L"MaxCapacityEx", kilobytes);
	wmi_free(tables.raw);
	add_instance(list, object);
}

static void fill_enclosure(const class_schema *schema, instance_list *list)
{
	firmware_tables tables;
	SYSTEM_POWER_STATUS power;
	const BYTE *strings, *found;
	class_object *object = make_object(schema, TRUE);
	LONG kind;
	if (!object)
		return;
	read_firmware(&tables);
	found = firmware_structure(&tables, 3, &strings);
	/* A machine with a battery is a notebook, any other a desktop, unless the firmware knows. */
	kind = found ? field(found, 0x05, 1) & 0x7f : GetSystemPowerStatus(&power) && !(power.BatteryFlag & 128) ? 10 : 3;
	put_names(object, L"System Enclosure");
	put_text(object, L"Tag", L"System Enclosure 0");
	put_numbers(object, L"ChassisTypes", &kind, 1);
	put_number(object, L"LockPresent", found && field(found, 0x05, 1) & 0x80);
	if (found) {
		put_string(object, L"Manufacturer", &tables, found, strings, 0x04);
		put_string(object, L"Version", &tables, found, strings, 0x06);
		put_string(object, L"SerialNumber", &tables, found, strings, 0x07);
		put_string(object, L"SMBIOSAssetTag", &tables, found, strings, 0x08);
	}
	wmi_free(tables.raw);
	add_instance(list, object);
}

static void fill_product(const class_schema *schema, instance_list *list)
{
	static const WCHAR bios[] = L"HARDWARE\\DESCRIPTION\\System\\BIOS";
	firmware_tables tables;
	const BYTE *strings, *found;
	class_object *object = make_object(schema, TRUE);
	WCHAR text[128];
	GUID id;
	if (!object)
		return;
	read_firmware(&tables);
	found = firmware_structure(&tables, 1, &strings);
	put_text(object, L"Caption", L"Computer System Product");
	put_text(object, L"Description", L"Computer System Product");
	put_text(object, L"IdentifyingNumber", L"0");
	put_text(object, L"Version", L"1.0");
	registry_text(HKEY_LOCAL_MACHINE, bios, L"SystemManufacturer", text, ARRAYSIZE(text));
	put_text(object, L"Vendor", text[0] ? text : L"Raven");
	registry_text(HKEY_LOCAL_MACHINE, bios, L"SystemProductName", text, ARRAYSIZE(text));
	put_text(object, L"Name", text[0] ? text : L"Raven");
	if (found) {
		put_string(object, L"Vendor", &tables, found, strings, 0x04);
		put_string(object, L"Name", &tables, found, strings, 0x05);
		put_string(object, L"Version", &tables, found, strings, 0x06);
		put_string(object, L"IdentifyingNumber", &tables, found, strings, 0x07);
		put_string(object, L"SKUNumber", &tables, found, strings, 0x19);
	}
	/* Without one of the firmware, the identifier of the installation stands for the machine's, so that it stays the same. */
	registry_text(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Cryptography", L"MachineGuid", text, ARRAYSIZE(text));
	if (found && found[1] >= 0x18) {
		CopyMemory(&id, found + 0x08, sizeof id);
		wsprintfW(text, L"%08X-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X", id.Data1, id.Data2, id.Data3, id.Data4[0], id.Data4[1], id.Data4[2], id.Data4[3],
			id.Data4[4], id.Data4[5], id.Data4[6], id.Data4[7]);
	}
	CharUpperW(text);
	put_text(object, L"UUID", text);
	wmi_free(tables.raw);
	add_instance(list, object);
}

static void fill_cache(const class_schema *schema, instance_list *list)
{
	static const WORD ways[][2] = {{1, 3}, {2, 4}, {4, 5}, {8, 7}, {16, 8}, {12, 9}, {24, 10}, {32, 11}, {48, 12}, {64, 13}, {20, 14}, {0xff, 6}};
	SYSTEM_LOGICAL_PROCESSOR_INFORMATION *all;
	DWORD size = 0;
	ULONG number = 0;
	GetLogicalProcessorInformation(NULL, &size);
	all = size ? wmi_alloc(size) : NULL;
	if (!all || !GetLogicalProcessorInformation(all, &size))
		size = 0;
	/* One instance for each level, of the size all its caches have together. */
	for (BYTE level = 1; level <= 3; level++) {
		const CACHE_DESCRIPTOR *found = NULL;
		ULONGLONG whole = 0;
		class_object *object;
		WCHAR text[32];
		for (DWORD i = 0; i < size / sizeof(*all); i++)
			if (all[i].Relationship == RelationCache && all[i].Cache.Level == level) {
				found = &all[i].Cache;
				whole += found->Size;
			}
		if (!found || !(object = make_object(schema, TRUE)))
			continue;
		wsprintfW(text, L"Cache Memory %u", number++);
		put_text(object, L"DeviceID", text);
		put_text(object, L"Name", L"Cache Memory");
		wsprintfW(text, L"L%u Cache", level);
		put_text(object, L"Purpose", text);
		put_text(object, L"Status", L"OK");
		put_number(object, L"Level", level + 2);
		put_number(object, L"CacheType", found->Type == CacheInstruction ? 3 : found->Type == CacheData && level > 1 ? 4 : 5);
		put_number(object, L"InstalledSize", whole / 1024);
		put_number(object, L"MaxCacheSize", whole / 1024);
		put_number(object, L"BlockSize", 1024);
		put_number(object, L"NumberOfBlocks", whole / 1024);
		put_number(object, L"LineSize", found->LineSize);
		put_number(object, L"Associativity", 2);
		for (ULONG i = 0; i < ARRAYSIZE(ways); i++)
			if (ways[i][0] == found->Associativity)
				put_number(object, L"Associativity", ways[i][1]);
		add_instance(list, object);
	}
	wmi_free(all);
}

static void fill_sound(const class_schema *schema, instance_list *list)
{
	const UINT count = waveOutGetNumDevs();
	for (UINT i = 0; i < count; i++) {
		WAVEOUTCAPSW caps;
		WCHAR id[64];
		class_object *object;
		if (waveOutGetDevCapsW(i, &caps, sizeof caps) != MMSYSERR_NOERROR || !(object = make_object(schema, TRUE)))
			continue;
		wsprintfW(id, L"HDAUDIO\\FUNC_01&VEN_1AF4&DEV_0022\\%u", i);
		put_names(object, caps.szPname);
		put_text(object, L"ProductName", caps.szPname);
		put_text(object, L"DeviceID", id);
		put_text(object, L"PNPDeviceID", id);
		put_text(object, L"Manufacturer", L"Raven");
		put_text(object, L"Status", L"OK");
		put_number(object, L"StatusInfo", 3);
		add_instance(list, object);
	}
}

static void fill_monitors(const class_schema *schema, instance_list *list)
{
	DISPLAY_DEVICEW adapter = {.cb = sizeof adapter};
	ULONG number = 0;
	const HDC screen = GetDC(NULL);
	const int across = GetDeviceCaps(screen, LOGPIXELSX), down = GetDeviceCaps(screen, LOGPIXELSY);
	ReleaseDC(NULL, screen);
	for (DWORD i = 0; EnumDisplayDevicesW(NULL, i, &adapter, 0); i++, adapter.cb = sizeof adapter) {
		DISPLAY_DEVICEW device = {.cb = sizeof device};
		DEVMODEW mode = {.dmSize = sizeof mode};
		class_object *object;
		WCHAR id[32];
		if (!(adapter.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) || !(object = make_object(schema, TRUE)))
			continue;
		const BOOL named = EnumDisplayDevicesW(adapter.DeviceName, 0, &device, 0) && device.DeviceString[0];
		wsprintfW(id, L"DesktopMonitor%u", ++number);
		put_names(object, named ? device.DeviceString : L"Generic PnP Monitor");
		put_text(object, L"MonitorType", named ? device.DeviceString : L"Generic PnP Monitor");
		put_text(object, L"MonitorManufacturer", L"(Standard monitor types)");
		put_text(object, L"DeviceID", id);
		if (named)
			put_text(object, L"PNPDeviceID", device.DeviceID);
		put_text(object, L"Status", L"OK");
		put_number(object, L"Availability", 3);
		put_number(object, L"PixelsPerXLogicalInch", across);
		put_number(object, L"PixelsPerYLogicalInch", down);
		if (EnumDisplaySettingsW(adapter.DeviceName, ENUM_CURRENT_SETTINGS, &mode)) {
			put_number(object, L"ScreenWidth", mode.dmPelsWidth);
			put_number(object, L"ScreenHeight", mode.dmPelsHeight);
		}
		add_instance(list, object);
	}
}

static void fill_controller(const class_schema *schema, instance_list *list)
{
	DISPLAY_DEVICEW adapter = {.cb = sizeof adapter};
	DEVMODEW mode = {.dmSize = sizeof mode};
	class_object *object = make_object(schema, TRUE);
	WCHAR text[64];
	if (!object)
		return;
	put_names(object, EnumDisplayDevicesW(NULL, 0, &adapter, 0) ? adapter.DeviceString : L"Current Display Controller Configuration");
	if (EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &mode)) {
		put_number(object, L"BitsPerPixel", mode.dmBitsPerPel);
		put_number(object, L"HorizontalResolution", mode.dmPelsWidth);
		put_number(object, L"VerticalResolution", mode.dmPelsHeight);
		put_number(object, L"RefreshRate", mode.dmDisplayFrequency);
		wsprintfW(text, L"%u by %u pixels, True Color, %u Hertz", mode.dmPelsWidth, mode.dmPelsHeight, mode.dmDisplayFrequency);
		put_text(object, L"VideoMode", text);
	}
	add_instance(list, object);
}

/* ---- the devices of the device tree ---- */

/* A text of a device, or the first one of a list. */
static BOOL device_text(HDEVINFO set, SP_DEVINFO_DATA *device, DWORD property, WCHAR *text, DWORD size)
{
	text[0] = 0;
	/* Two zeros end the text whatever the buffer holds. */
	ZeroMemory(text, size * sizeof(*text));
	return SetupDiGetDeviceRegistryPropertyW(set, device, property, NULL, (BYTE *)text, (size - 2) * sizeof(*text), NULL) && text[0];
}

static void put_device_text(class_object *object, const WCHAR *name, HDEVINFO set, SP_DEVINFO_DATA *device, DWORD property)
{
	WCHAR text[256];
	if (device_text(set, device, property, text, ARRAYSIZE(text)))
		put_text(object, name, text);
}

static void put_device_list(class_object *object, const WCHAR *name, HDEVINFO set, SP_DEVINFO_DATA *device, DWORD property)
{
	WCHAR text[1024];
	const WCHAR *parts[16];
	ULONG count = 0;
	if (!device_text(set, device, property, text, ARRAYSIZE(text)))
		return;
	for (const WCHAR *at = text; *at && count < ARRAYSIZE(parts); at += lstrlenW(at) + 1)
		parts[count++] = at;
	put_texts(object, name, parts, count);
}

/* What a device calls itself: its friendly name, or else its description. */
static void device_title(HDEVINFO set, SP_DEVINFO_DATA *device, WCHAR *text, DWORD size)
{
	if (!device_text(set, device, SPDRP_FRIENDLYNAME, text, size) && !device_text(set, device, SPDRP_DEVICEDESC, text, size))
		lstrcpynW(text, L"Unknown Device", size);
}

static void fill_devices(const class_schema *schema, instance_list *list)
{
	const BOOL keys = same_text(schema->name, L"Win32_Keyboard"), mice = same_text(schema->name, L"Win32_PointingDevice");
	const HDEVINFO set = SetupDiGetClassDevsW(NULL, NULL, NULL, DIGCF_PRESENT | DIGCF_ALLCLASSES);
	SP_DEVINFO_DATA device = {sizeof device};
	if (set != INVALID_HANDLE_VALUE) {
		for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &device); i++) {
			WCHAR id[256], title[256], kind[64], guid[40];
			class_object *object;
			device_text(set, &device, SPDRP_CLASS, kind, ARRAYSIZE(kind));
			if ((keys && !same_text(kind, L"Keyboard")) || (mice && !same_text(kind, L"Mouse")) || !SetupDiGetDeviceInstanceIdW(set, &device, id, ARRAYSIZE(id), NULL) ||
				!(object = make_object(schema, TRUE)))
				continue;
			device_title(set, &device, title, ARRAYSIZE(title));
			put_names(object, title);
			put_text(object, L"DeviceID", id);
			put_text(object, L"PNPDeviceID", id);
			put_text(object, L"Status", L"OK");
			if (keys) {
				put_text(object, L"Layout", L"00000409");
				put_number(object, L"NumberOfFunctionKeys", 12);
			} else if (mice) {
				put_text(object, L"HardwareType", title);
				put_device_text(object, L"Manufacturer", set, &device, SPDRP_MFG);
				put_number(object, L"NumberOfButtons", GetSystemMetrics(SM_CMOUSEBUTTONS));
				put_number(object, L"PointingType", 2);
			} else {
				if (StringFromGUID2(&device.ClassGuid, guid, ARRAYSIZE(guid)))
					put_text(object, L"ClassGuid", guid);
				if (kind[0])
					put_text(object, L"PNPClass", kind);
				put_device_text(object, L"Manufacturer", set, &device, SPDRP_MFG);
				put_device_text(object, L"Service", set, &device, SPDRP_SERVICE);
				put_device_list(object, L"HardwareID", set, &device, SPDRP_HARDWAREID);
				put_device_list(object, L"CompatibleID", set, &device, SPDRP_COMPATIBLEIDS);
				put_number(object, L"ConfigManagerErrorCode", 0);
				put_number(object, L"Present", 1);
			}
			add_instance(list, object);
		}
		SetupDiDestroyDeviceInfoList(set);
	}
	/* The keyboard and the mouse of the desktop are always there, also when no device of the tree stands for them. */
	if (!list->count && (keys || mice)) {
		class_object *object = make_object(schema, TRUE);
		const WCHAR *id = keys ? L"ACPI\\PNP0303\\0" : L"ACPI\\PNP0F03\\0";
		if (!object)
			return;
		put_names(object, keys ? L"Enhanced (101- or 102-key)" : L"HID-compliant mouse");
		put_text(object, L"DeviceID", id);
		put_text(object, L"PNPDeviceID", id);
		put_text(object, L"Status", L"OK");
		if (keys) {
			put_text(object, L"Layout", L"00000409");
			put_number(object, L"NumberOfFunctionKeys", 12);
		} else {
			put_number(object, L"NumberOfButtons", GetSystemMetrics(SM_CMOUSEBUTTONS));
			put_number(object, L"PointingType", 2);
		}
		add_instance(list, object);
	}
}

static void fill_battery(const class_schema *schema, instance_list *list)
{
	SYSTEM_POWER_STATUS power;
	class_object *object;
	if (!GetSystemPowerStatus(&power) || power.BatteryFlag == 255 || power.BatteryFlag & 128 || !(object = make_object(schema, TRUE)))
		return;
	put_names(object, L"Internal Battery");
	put_text(object, L"DeviceID", L"Raven Battery");
	put_text(object, L"Status", L"OK");
	put_number(object, L"Availability", power.ACLineStatus == 1 ? 2 : 3);
	/* Being charged, on the mains, critical, low, or running down. */
	put_number(object, L"BatteryStatus", power.BatteryFlag & 8 ? 6 : power.ACLineStatus == 1 ? 2 : power.BatteryFlag & 4 ? 5 : power.BatteryFlag & 2 ? 4 : 1);
	put_number(object, L"Chemistry", 6);
	if (power.BatteryLifePercent <= 100)
		put_number(object, L"EstimatedChargeRemaining", power.BatteryLifePercent);
	/* The number Windows gives while the mains feed the machine. */
	put_number(object, L"EstimatedRunTime", power.BatteryLifeTime == (DWORD)-1 ? 71582788 : power.BatteryLifeTime / 60);
	add_instance(list, object);
}

static void fill_firmware(const class_schema *schema, instance_list *list)
{
	firmware_tables tables;
	class_object *object;
	read_firmware(&tables);
	if (tables.raw && tables.size && (object = make_object(schema, TRUE))) {
		put_text(object, L"InstanceName", L"SMBiosData");
		put_number(object, L"Active", 1);
		put_number(object, L"Used20CallingMethod", tables.raw[0]);
		put_number(object, L"SmbiosMajorVersion", tables.raw[1]);
		put_number(object, L"SmbiosMinorVersion", tables.raw[2]);
		put_number(object, L"DmiRevision", tables.raw[3]);
		put_number(object, L"Size", tables.size);
		put_bytes(object, L"SMBiosData", tables.data, tables.size);
		add_instance(list, object);
	}
	wmi_free(tables.raw);
}

static const class_schema schemas[] = {
	{L"Win32_PhysicalMemory", PROPERTIES(memory), fill_memory},
	{L"Win32_PhysicalMemoryArray", PROPERTIES(memory_array), fill_memory_array},
	{L"Win32_SystemEnclosure", PROPERTIES(enclosure), fill_enclosure},
	{L"Win32_ComputerSystemProduct", PROPERTIES(product), fill_product},
	{L"Win32_CacheMemory", PROPERTIES(cache), fill_cache},
	{L"Win32_SoundDevice", PROPERTIES(sound), fill_sound},
	{L"Win32_DesktopMonitor", PROPERTIES(monitor), fill_monitors},
	{L"Win32_DisplayControllerConfiguration", PROPERTIES(controller), fill_controller},
	{L"Win32_PnPEntity", PROPERTIES(entity), fill_devices},
	{L"Win32_Keyboard", PROPERTIES(keyboard), fill_devices},
	{L"Win32_PointingDevice", PROPERTIES(pointer), fill_devices},
	{L"Win32_Battery", PROPERTIES(battery), fill_battery},
	{L"MSSmBios_RawSMBiosTables", PROPERTIES(firmware), fill_firmware, .space = L"wmi"},
};
const schema_table hardware_classes = {PROPERTIES(schemas)};
