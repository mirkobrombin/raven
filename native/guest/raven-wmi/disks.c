/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven management instrumentation component: disks. The machine has one, which holds the system drive in its one partition; the other drives of the
 * prefix are volumes of their own. Files and folders are only looked up by their path, as a query without one would walk whole disks. */
#include "wmi.h"
#include <winioctl.h>
#include <winver.h>

#define DISK L"\\\\.\\PHYSICALDRIVE0"
#define PARTITION L"Disk #0, Partition #0"

static const class_property logical_disk[] = {
	{L"Access", CIM_UINT16}, {L"Caption", CIM_STRING}, {L"Compressed", CIM_BOOLEAN}, {L"CreationClassName", CIM_STRING}, {L"Description", CIM_STRING},
	{L"DeviceID", CIM_STRING, TRUE}, {L"DriveType", CIM_UINT32}, {L"FileSystem", CIM_STRING}, {L"FreeSpace", CIM_UINT64}, {L"MaximumComponentLength", CIM_UINT32},
	{L"MediaType", CIM_UINT32}, {L"Name", CIM_STRING}, {L"ProviderName", CIM_STRING}, {L"Size", CIM_UINT64}, {L"Status", CIM_STRING},
	{L"SupportsFileBasedCompression", CIM_BOOLEAN}, {L"SystemName", CIM_STRING}, {L"VolumeName", CIM_STRING}, {L"VolumeSerialNumber", CIM_STRING},
};
static const class_property volume[] = {
	{L"BlockSize", CIM_UINT64}, {L"BootVolume", CIM_BOOLEAN}, {L"Capacity", CIM_UINT64}, {L"Caption", CIM_STRING}, {L"DeviceID", CIM_STRING, TRUE},
	{L"DriveLetter", CIM_STRING}, {L"DriveType", CIM_UINT32}, {L"FileSystem", CIM_STRING}, {L"FreeSpace", CIM_UINT64}, {L"Label", CIM_STRING}, {L"Name", CIM_STRING},
	{L"SerialNumber", CIM_UINT32}, {L"SystemVolume", CIM_BOOLEAN},
};
static const class_property partition[] = {
	{L"BlockSize", CIM_UINT64}, {L"Bootable", CIM_BOOLEAN}, {L"BootPartition", CIM_BOOLEAN}, {L"Caption", CIM_STRING}, {L"Description", CIM_STRING},
	{L"DeviceID", CIM_STRING, TRUE}, {L"DiskIndex", CIM_UINT32}, {L"Index", CIM_UINT32}, {L"Name", CIM_STRING}, {L"NumberOfBlocks", CIM_UINT64},
	{L"PNPDeviceID", CIM_STRING}, {L"PrimaryPartition", CIM_BOOLEAN}, {L"Size", CIM_UINT64}, {L"StartingOffset", CIM_UINT64}, {L"Type", CIM_STRING},
};
static const class_property tie[] = {{L"Antecedent", CIM_REFERENCE, TRUE}, {L"Dependent", CIM_REFERENCE, TRUE}};
static const class_property drive_tie[] = {
	{L"Antecedent", CIM_REFERENCE, TRUE}, {L"Dependent", CIM_REFERENCE, TRUE}, {L"EndingAddress", CIM_UINT64}, {L"StartingAddress", CIM_UINT64},
};
static const class_property media[] = {{L"Removable", CIM_BOOLEAN}, {L"SerialNumber", CIM_STRING}, {L"Tag", CIM_STRING, TRUE}};
static const class_property optical[] = {
	{L"Availability", CIM_UINT16}, {L"Caption", CIM_STRING}, {L"Description", CIM_STRING}, {L"DeviceID", CIM_STRING, TRUE}, {L"Drive", CIM_STRING}, {L"Id", CIM_STRING},
	{L"MediaLoaded", CIM_BOOLEAN}, {L"MediaType", CIM_STRING}, {L"Name", CIM_STRING}, {L"PNPDeviceID", CIM_STRING}, {L"Status", CIM_STRING}, {L"VolumeName", CIM_STRING},
};
static const class_property storage_disk[] = {
	{L"AllocatedSize", CIM_UINT64}, {L"BusType", CIM_UINT16}, {L"CanPool", CIM_BOOLEAN}, {L"Description", CIM_STRING}, {L"DeviceId", CIM_STRING, TRUE},
	{L"FirmwareVersion", CIM_STRING}, {L"FriendlyName", CIM_STRING}, {L"HealthStatus", CIM_UINT16}, {L"LogicalSectorSize", CIM_UINT64}, {L"Manufacturer", CIM_STRING},
	{L"MediaType", CIM_UINT16}, {L"Model", CIM_STRING}, {L"OperationalStatus", CIM_UINT16 | CIM_FLAG_ARRAY}, {L"PhysicalSectorSize", CIM_UINT64},
	{L"SerialNumber", CIM_STRING}, {L"Size", CIM_UINT64}, {L"SpindleSpeed", CIM_UINT32}, {L"UniqueId", CIM_STRING}, {L"Usage", CIM_UINT16},
};
static const class_property file[] = {
	{L"AccessMask", CIM_UINT32}, {L"Archive", CIM_BOOLEAN}, {L"Caption", CIM_STRING}, {L"CreationDate", CIM_DATETIME}, {L"Description", CIM_STRING}, {L"Drive", CIM_STRING},
	{L"EightDotThreeFileName", CIM_STRING}, {L"Extension", CIM_STRING}, {L"FileName", CIM_STRING}, {L"FileSize", CIM_UINT64}, {L"FileType", CIM_STRING},
	{L"Hidden", CIM_BOOLEAN}, {L"LastAccessed", CIM_DATETIME}, {L"LastModified", CIM_DATETIME}, {L"Manufacturer", CIM_STRING}, {L"Name", CIM_STRING, TRUE},
	{L"Path", CIM_STRING}, {L"Readable", CIM_BOOLEAN}, {L"System", CIM_BOOLEAN}, {L"Version", CIM_STRING}, {L"Writeable", CIM_BOOLEAN},
};

static WCHAR system_drive(void)
{
	WCHAR folder[MAX_PATH];
	return GetSystemDirectoryW(folder, ARRAYSIZE(folder)) ? folder[0] : L'C';
}

static void serial_text(WCHAR *text)
{
	WCHAR root[] = {system_drive(), ':', '\\', 0};
	DWORD serial = 0;
	GetVolumeInformationW(root, NULL, 0, &serial, NULL, NULL, NULL, 0);
	wsprintfW(text, L"%08X", serial);
}

/* The next drive after a letter that has one, or zero. */
static WCHAR next_drive(WCHAR after)
{
	const DWORD drives = GetLogicalDrives();
	for (WCHAR letter = after ? after + 1 : 'A'; letter <= 'Z'; letter++)
		if (drives >> (letter - 'A') & 1)
			return letter;
	return 0;
}
