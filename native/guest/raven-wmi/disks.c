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

static void fill_logical_disks(const class_schema *schema, instance_list *list)
{
	static const WCHAR *const kinds[] = {L"Unknown", L"No Root Directory", L"Removable Disk", L"Local Fixed Disk", L"Network Connection", L"CD-ROM Disc", L"RAM Disk"};
	WCHAR computer[MAX_COMPUTERNAME_LENGTH + 1];
	computer_name(computer, ARRAYSIZE(computer));
	for (WCHAR letter = 0; (letter = next_drive(letter));) {
		const WCHAR root[] = {letter, ':', '\\', 0}, name[] = {letter, ':', 0};
		const UINT kind = GetDriveTypeW(root);
		class_object *object = make_object(schema, TRUE);
		WCHAR label[64], format[32], text[16];
		ULARGE_INTEGER left, whole;
		DWORD serial, longest, flags;
		if (!object)
			return;
		put_text(object, L"DeviceID", name);
		put_text(object, L"Name", name);
		put_text(object, L"Caption", name);
		put_text(object, L"CreationClassName", L"Win32_LogicalDisk");
		put_text(object, L"SystemName", computer);
		put_text(object, L"Description", kinds[kind < ARRAYSIZE(kinds) ? kind : 0]);
		put_number(object, L"DriveType", kind);
		put_number(object, L"MediaType", kind == DRIVE_FIXED ? 12 : kind == DRIVE_REMOVABLE || kind == DRIVE_CDROM ? 11 : 0);
		if (GetVolumeInformationW(root, label, ARRAYSIZE(label), &serial, &longest, &flags, format, ARRAYSIZE(format))) {
			put_text(object, L"VolumeName", label);
			put_text(object, L"FileSystem", format);
			wsprintfW(text, L"%08X", serial);
			put_text(object, L"VolumeSerialNumber", text);
			put_number(object, L"MaximumComponentLength", longest);
			put_number(object, L"Compressed", 0);
			put_number(object, L"SupportsFileBasedCompression", (flags & FILE_FILE_COMPRESSION) != 0);
		}
		if (GetDiskFreeSpaceExW(root, NULL, &whole, &left)) {
			put_number(object, L"FreeSpace", left.QuadPart);
			put_number(object, L"Size", whole.QuadPart);
		}
		add_instance(list, object);
	}
}

static void fill_volumes(const class_schema *schema, instance_list *list)
{
	const WCHAR boot = system_drive();
	for (WCHAR letter = 0; (letter = next_drive(letter));) {
		const WCHAR root[] = {letter, ':', '\\', 0}, name[] = {letter, ':', 0};
		class_object *object = make_object(schema, TRUE);
		WCHAR id[64], label[64], format[32];
		ULARGE_INTEGER left, whole;
		DWORD serial, sectors, bytes, clusters, total;
		if (!object)
			return;
		put_text(object, L"DeviceID", GetVolumeNameForVolumeMountPointW(root, id, ARRAYSIZE(id)) ? id : root);
		put_text(object, L"DriveLetter", name);
		put_text(object, L"Name", root);
		put_text(object, L"Caption", root);
		put_number(object, L"DriveType", GetDriveTypeW(root));
		put_number(object, L"BootVolume", letter == boot);
		put_number(object, L"SystemVolume", letter == boot);
		if (GetVolumeInformationW(root, label, ARRAYSIZE(label), &serial, NULL, NULL, format, ARRAYSIZE(format))) {
			put_text(object, L"Label", label);
			put_text(object, L"FileSystem", format);
			put_number(object, L"SerialNumber", serial);
		}
		if (GetDiskFreeSpaceW(root, &sectors, &bytes, &clusters, &total))
			put_number(object, L"BlockSize", (ULONGLONG)sectors * bytes);
		if (GetDiskFreeSpaceExW(root, NULL, &whole, &left)) {
			put_number(object, L"FreeSpace", left.QuadPart);
			put_number(object, L"Capacity", whole.QuadPart);
		}
		add_instance(list, object);
	}
}

static void fill_partitions(const class_schema *schema, instance_list *list)
{
	const WCHAR root[] = {system_drive(), ':', '\\', 0};
	class_object *object = make_object(schema, TRUE);
	ULARGE_INTEGER whole = {{0}};
	if (!object)
		return;
	GetDiskFreeSpaceExW(root, NULL, &whole, NULL);
	put_text(object, L"DeviceID", PARTITION);
	put_text(object, L"Name", PARTITION);
	put_text(object, L"Caption", PARTITION);
	put_text(object, L"Description", L"GPT: Basic Data");
	put_text(object, L"Type", L"GPT: Basic Data");
	put_number(object, L"DiskIndex", 0);
	put_number(object, L"Index", 0);
	put_number(object, L"Bootable", 1);
	put_number(object, L"BootPartition", 1);
	put_number(object, L"PrimaryPartition", 1);
	put_number(object, L"BlockSize", 512);
	put_number(object, L"NumberOfBlocks", whole.QuadPart / 512);
	put_number(object, L"Size", whole.QuadPart);
	put_number(object, L"StartingOffset", 1048576);
	add_instance(list, object);
}

static void fill_drive_partitions(const class_schema *schema, instance_list *list)
{
	class_object *object = make_object(schema, TRUE);
	if (!object)
		return;
	put_reference(object, L"Antecedent", L"Win32_DiskDrive", L"DeviceID", DISK);
	put_reference(object, L"Dependent", L"Win32_DiskPartition", L"DeviceID", PARTITION);
	add_instance(list, object);
}

static void fill_logical_partitions(const class_schema *schema, instance_list *list)
{
	const WCHAR name[] = {system_drive(), ':', 0}, root[] = {name[0], ':', '\\', 0};
	class_object *object = make_object(schema, TRUE);
	ULARGE_INTEGER whole = {{0}};
	if (!object)
		return;
	GetDiskFreeSpaceExW(root, NULL, &whole, NULL);
	put_reference(object, L"Antecedent", L"Win32_DiskPartition", L"DeviceID", PARTITION);
	put_reference(object, L"Dependent", L"Win32_LogicalDisk", L"DeviceID", name);
	put_number(object, L"StartingAddress", 1048576);
	put_number(object, L"EndingAddress", 1048576 + whole.QuadPart - 1);
	add_instance(list, object);
}

static void fill_media(const class_schema *schema, instance_list *list)
{
	class_object *object = make_object(schema, TRUE);
	WCHAR serial[16];
	if (!object)
		return;
	serial_text(serial);
	put_text(object, L"Tag", DISK);
	put_text(object, L"SerialNumber", serial);
	add_instance(list, object);
}

static void fill_optical(const class_schema *schema, instance_list *list)
{
	for (WCHAR letter = 0; (letter = next_drive(letter));) {
		const WCHAR root[] = {letter, ':', '\\', 0}, name[] = {letter, ':', 0};
		WCHAR label[64], id[48];
		class_object *object;
		if (GetDriveTypeW(root) != DRIVE_CDROM)
			continue;
		if (!(object = make_object(schema, TRUE)))
			return;
		wsprintfW(id, L"SCSI\\CDROM&VEN_RAVEN&PROD_CD-ROM\\%06X", letter - 'A');
		put_text(object, L"DeviceID", id);
		put_text(object, L"PNPDeviceID", id);
		put_text(object, L"Drive", name);
		put_text(object, L"Id", name);
		put_text(object, L"Name", L"Raven CD-ROM");
		put_text(object, L"Caption", L"Raven CD-ROM");
		put_text(object, L"Description", L"CD-ROM Drive");
		put_text(object, L"MediaType", L"DVD-ROM");
		put_text(object, L"Status", L"OK");
		put_number(object, L"Availability", 3);
		if (GetVolumeInformationW(root, label, ARRAYSIZE(label), NULL, NULL, NULL, NULL, 0)) {
			put_text(object, L"VolumeName", label);
			put_number(object, L"MediaLoaded", 1);
		} else
			put_number(object, L"MediaLoaded", 0);
		add_instance(list, object);
	}
}

static void fill_storage(const class_schema *schema, instance_list *list)
{
	static const LONG fine[] = {2};
	const WCHAR root[] = {system_drive(), ':', '\\', 0};
	class_object *object = make_object(schema, TRUE);
	ULARGE_INTEGER whole = {{0}};
	WCHAR serial[16];
	if (!object)
		return;
	GetDiskFreeSpaceExW(root, NULL, &whole, NULL);
	serial_text(serial);
	put_text(object, L"DeviceId", L"0");
	put_text(object, L"FriendlyName", L"Raven Virtual Disk");
	put_text(object, L"Model", L"Raven Virtual Disk");
	put_text(object, L"Manufacturer", L"Raven");
	put_text(object, L"FirmwareVersion", L"1.0");
	put_text(object, L"SerialNumber", serial);
	put_text(object, L"UniqueId", serial);
	put_number(object, L"AllocatedSize", whole.QuadPart);
	put_number(object, L"Size", whole.QuadPart);
	put_number(object, L"BusType", 17);
	/* A solid state disk, which programs treat as one without seeking. */
	put_number(object, L"MediaType", 4);
	put_number(object, L"SpindleSpeed", 0);
	put_number(object, L"HealthStatus", 0);
	put_number(object, L"CanPool", 0);
	put_number(object, L"Usage", 1);
	put_number(object, L"LogicalSectorSize", 512);
	put_number(object, L"PhysicalSectorSize", 4096);
	put_numbers(object, L"OperationalStatus", fine, 1);
	add_instance(list, object);
}

/* ---- files and folders ---- */

static void put_version(class_object *object, const WCHAR *path)
{
	const DWORD size = GetFileVersionInfoSizeW(path, NULL);
	void *block = size ? wmi_alloc(size) : NULL;
	VS_FIXEDFILEINFO *fixed;
	struct { WORD language, page; } *translation;
	WCHAR text[64], *maker;
	UINT length;
	if (block && GetFileVersionInfoW(path, 0, size, block)) {
		if (VerQueryValueW(block, L"\\", (void **)&fixed, &length) && length) {
			wsprintfW(text, L"%u.%u.%u.%u", HIWORD(fixed->dwFileVersionMS), LOWORD(fixed->dwFileVersionMS), HIWORD(fixed->dwFileVersionLS), LOWORD(fixed->dwFileVersionLS));
			put_text(object, L"Version", text);
		}
		if (VerQueryValueW(block, L"\\VarFileInfo\\Translation", (void **)&translation, &length) && length >= sizeof *translation) {
			wsprintfW(text, L"\\StringFileInfo\\%04x%04x\\CompanyName", translation->language, translation->page);
			if (VerQueryValueW(block, text, (void **)&maker, &length) && length)
				put_text(object, L"Manufacturer", maker);
		}
	}
	wmi_free(block);
}

static void fill_files(const class_schema *schema, instance_list *list)
{
	const BOOL folders = same_text(schema->name, L"Win32_Directory");
	WIN32_FILE_ATTRIBUTE_DATA found;
	WCHAR path[MAX_PATH], text[MAX_PATH], drive[3] = L"";
	class_object *object;
	ULARGE_INTEGER size;
	if (!list->wanted || lstrlenW(list->wanted) >= MAX_PATH || !GetFileAttributesExW(list->wanted, GetFileExInfoStandard, &found) ||
		folders != !!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || !(object = make_object(schema, TRUE)))
		return;
	/* A path is told in small letters, whatever the case of the one asked for. */
	lstrcpyW(path, list->wanted);
	CharLowerW(path);
	put_text(object, L"Name", path);
	put_text(object, L"Caption", path);
	put_text(object, L"Description", path);
	if (GetShortPathNameW(path, text, ARRAYSIZE(text)))
		put_text(object, L"EightDotThreeFileName", text);
	if (path[1] == ':') {
		lstrcpynW(drive, path, ARRAYSIZE(drive));
		put_text(object, L"Drive", drive);
	}
	WCHAR *name = path, *dot = NULL, *at;
	for (at = path; *at; at++)
		if (*at == '\\')
			name = at + 1;
	for (at = name; *at; at++)
		if (*at == '.')
			dot = at;
	if (dot && !folders) {
		put_text(object, L"Extension", dot + 1);
		wsprintfW(text, L"%s File", dot + 1);
		put_text(object, L"FileType", text);
		*dot = 0;
	} else
		put_text(object, L"FileType", folders ? L"File Folder" : L"File");
	put_text(object, L"FileName", name);
	*name = 0;
	if (path[0] && path[1] == ':')
		put_text(object, L"Path", path + 2);
	size.HighPart = found.nFileSizeHigh;
	size.LowPart = found.nFileSizeLow;
	if (!folders) {
		put_number(object, L"FileSize", size.QuadPart);
		put_version(object, list->wanted);
	}
	put_time(object, L"CreationDate", &found.ftCreationTime);
	put_time(object, L"LastAccessed", &found.ftLastAccessTime);
	put_time(object, L"LastModified", &found.ftLastWriteTime);
	put_number(object, L"Archive", (found.dwFileAttributes & FILE_ATTRIBUTE_ARCHIVE) != 0);
	put_number(object, L"Hidden", (found.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) != 0);
	put_number(object, L"System", (found.dwFileAttributes & FILE_ATTRIBUTE_SYSTEM) != 0);
	put_number(object, L"Readable", 1);
	put_number(object, L"Writeable", !(found.dwFileAttributes & FILE_ATTRIBUTE_READONLY));
	put_number(object, L"AccessMask", found.dwFileAttributes & FILE_ATTRIBUTE_READONLY ? FILE_GENERIC_READ | FILE_GENERIC_EXECUTE : FILE_ALL_ACCESS);
	add_instance(list, object);
}

static const class_schema schemas[] = {
	{L"Win32_LogicalDisk", PROPERTIES(logical_disk), fill_logical_disks},
	{L"Win32_Volume", PROPERTIES(volume), fill_volumes},
	{L"Win32_DiskPartition", PROPERTIES(partition), fill_partitions},
	{L"Win32_DiskDriveToDiskPartition", PROPERTIES(tie), fill_drive_partitions},
	{L"Win32_LogicalDiskToPartition", PROPERTIES(drive_tie), fill_logical_partitions},
	{L"Win32_PhysicalMedia", PROPERTIES(media), fill_media},
	{L"Win32_CDROMDrive", PROPERTIES(optical), fill_optical},
	{L"Win32_Directory", PROPERTIES(file), fill_files},
	{L"CIM_DataFile", PROPERTIES(file), fill_files},
	{L"MSFT_PhysicalDisk", PROPERTIES(storage_disk), fill_storage, .space = L"Microsoft\\Windows\\Storage"},
};
const schema_table disk_classes = {PROPERTIES(schemas)};
