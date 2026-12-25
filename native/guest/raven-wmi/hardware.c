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
