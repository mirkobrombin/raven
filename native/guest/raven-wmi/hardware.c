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
