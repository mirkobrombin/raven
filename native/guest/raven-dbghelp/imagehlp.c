/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "dbghelp.h"
#include <wintrust.h>
#include <imagehlp.h>

/* imagehlp.dll: opening images to read or change them, their checksums, certificates and addresses. Its other names are dbghelp's. */

typedef union headers {
	IMAGE_NT_HEADERS32 narrow;
	IMAGE_NT_HEADERS64 wide;
} headers;

static BOOL is_wide(const headers *of) { return of->narrow.OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC; }

static IMAGE_DATA_DIRECTORY *directory_of(headers *of, int index)
{
	return (is_wide(of) ? of->wide.OptionalHeader.DataDirectory : of->narrow.OptionalHeader.DataDirectory) + index;
}

/* The headers of an image whose bytes are all here. */
static headers *headers_in(void *view, DWORD size)
{
	const IMAGE_DOS_HEADER *dos = view;
	if (size < sizeof *dos || dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 || (ULONGLONG)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS32) > size)
		return NULL;
	headers *found = (headers *)((BYTE *)view + dos->e_lfanew);
	if (found->narrow.Signature != IMAGE_NT_SIGNATURE || (is_wide(found) && (ULONGLONG)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS64) > size))
		return NULL;
	return found;
}

static IMAGE_SECTION_HEADER *sections_of(headers *of)
{
	return (IMAGE_SECTION_HEADER *)((BYTE *)&of->narrow.OptionalHeader + of->narrow.FileHeader.SizeOfOptionalHeader);
}

/* The bytes of the file that hold an address of the loaded image. */
static BYTE *bytes_at(headers *of, BYTE *view, DWORD size, DWORD rva, DWORD length)
{
	const IMAGE_SECTION_HEADER *section = sections_of(of);
	for (WORD i = 0; i < of->narrow.FileHeader.NumberOfSections; ++i, ++section)
		if (rva >= section->VirtualAddress && rva - section->VirtualAddress < section->SizeOfRawData) {
			const ULONGLONG at = (ULONGLONG)rva - section->VirtualAddress + section->PointerToRawData;
			return at + length <= size ? view + at : NULL;
		}
	return NULL;
}

/* The sum of the file's 16-bit words with the carries put back, without the field it is stored in, and the file's size. */
API(PIMAGE_NT_HEADERS) CheckSumMappedFile(PVOID base, DWORD size, PDWORD stored, PDWORD computed)
{
	headers *found = headers_in(base, size);
	const BYTE *bytes = base;
	const size_t field = found ? (size_t)((BYTE *)&found->narrow.OptionalHeader.CheckSum - bytes) : (size_t)-1;
	DWORD sum = 0;
	for (DWORD at = 0; at < size; at += 2) {
		if (at >= field && at < field + 4)
			continue;
		sum += bytes[at] | (at + 1 < size ? (DWORD)bytes[at + 1] << 8 : 0);
		sum = (sum & 0xffff) + (sum >> 16);
	}
	sum = (sum & 0xffff) + (sum >> 16);
	if (stored)
		*stored = found ? found->narrow.OptionalHeader.CheckSum : 0;
	if (computed)
		*computed = sum + size;
	return (IMAGE_NT_HEADERS *)found;
}

API(DWORD) MapFileAndCheckSumW(PCWSTR name, PDWORD stored, PDWORD computed)
{
	DWORD result = CHECKSUM_SUCCESS;
	const HANDLE file = CreateFileW(name, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return CHECKSUM_OPEN_FAILURE;
	const HANDLE map = CreateFileMappingW(file, NULL, PAGE_READONLY, 0, 0, NULL);
	void *view = map ? MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0) : NULL;
	if (!map)
		result = CHECKSUM_MAP_FAILURE;
	else if (!view)
		result = CHECKSUM_MAPVIEW_FAILURE;
	else
		CheckSumMappedFile(view, GetFileSize(file, NULL), stored, computed);
	if (view)
		UnmapViewOfFile(view);
	if (map)
		CloseHandle(map);
	CloseHandle(file);
	return result;
}

API(DWORD) MapFileAndCheckSumA(PCSTR name, PDWORD stored, PDWORD computed)
{
	WCHAR *wide = wide_copy(name);
	const DWORD result = wide ? MapFileAndCheckSumW(wide, stored, computed) : CHECKSUM_UNICODE_FAILURE;
	release(wide);
	return result;
}

API(BOOL) MapAndLoad(PCSTR name, PCSTR path, PLOADED_IMAGE out, BOOL library, BOOL read_only)
{
	char full[MAX_PATH];
	memset(out, 0, sizeof *out);
	if (!SearchPathA(path, name, library ? ".dll" : ".exe", sizeof full, full, NULL))
		return set_error(ERROR_FILE_NOT_FOUND);
	const HANDLE file = CreateFileA(full, GENERIC_READ | (read_only ? 0 : GENERIC_WRITE), FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return FALSE;
	const HANDLE map = CreateFileMappingW(file, NULL, read_only ? PAGE_READONLY : PAGE_READWRITE, 0, 0, NULL);
	BYTE *view = map ? MapViewOfFile(map, read_only ? FILE_MAP_READ : FILE_MAP_WRITE, 0, 0, 0) : NULL;
	const DWORD size = GetFileSize(file, NULL);
	if (map)
		CloseHandle(map);
	headers *found = view ? headers_in(view, size) : NULL;
	const size_t length = length_of(full) + 1;
	char *kept = found ? grab(length) : NULL;
	if (!kept) {
		if (view)
			UnmapViewOfFile(view);
		CloseHandle(file);
		return set_error(ERROR_BAD_EXE_FORMAT);
	}
	copy_text(kept, length, full);
	out->ModuleName = kept;
	/* A file only read is closed once it is mapped. */
	out->hFile = read_only ? INVALID_HANDLE_VALUE : file;
	if (read_only)
		CloseHandle(file);
	out->MappedAddress = view;
	out->FileHeader = (void *)found;
	out->Sections = out->LastRvaSection = sections_of(found);
	out->NumberOfSections = found->narrow.FileHeader.NumberOfSections;
	out->Characteristics = found->narrow.FileHeader.Characteristics;
	out->fSystemImage = (out->Characteristics & IMAGE_FILE_SYSTEM) != 0;
	out->fReadOnly = read_only != 0;
	out->SizeOfImage = size;
	out->Links.Flink = out->Links.Blink = &out->Links;
	return TRUE;
}

/* What was changed gets a new checksum. */
API(BOOL) UnMapAndLoad(PLOADED_IMAGE image)
{
	if (!image->MappedAddress)
		return set_error(ERROR_INVALID_PARAMETER);
	if (!image->fReadOnly) {
		DWORD stored, computed;
		headers *found = (headers *)CheckSumMappedFile(image->MappedAddress, GetFileSize(image->hFile, NULL), &stored, &computed);
		if (found && stored)
			found->narrow.OptionalHeader.CheckSum = computed;
		FlushViewOfFile(image->MappedAddress, 0);
	}
	UnmapViewOfFile(image->MappedAddress);
	if (image->hFile != INVALID_HANDLE_VALUE)
		CloseHandle(image->hFile);
	release(image->ModuleName);
	image->MappedAddress = NULL;
	image->ModuleName = NULL;
	return TRUE;
}

/* The images ImageLoad opened, found again by their names. */
static LIST_ENTRY loaded = {&loaded, &loaded};

API(PLOADED_IMAGE) ImageLoad(PCSTR name, PCSTR path)
{
	for (LIST_ENTRY *at = loaded.Flink; at != &loaded; at = at->Flink) {
		LOADED_IMAGE *one = CONTAINING_RECORD(at, LOADED_IMAGE, Links);
		if (!lstrcmpiA(one->ModuleName, name))
			return one;
	}
	LOADED_IMAGE *made = grab(sizeof *made);
	if (!made || !MapAndLoad(name, path, made, TRUE, TRUE)) {
		const DWORD error = GetLastError();
		release(made);
		SetLastError(error);
		return NULL;
	}
	made->Links.Flink = &loaded;
	made->Links.Blink = loaded.Blink;
	loaded.Blink->Flink = &made->Links;
	loaded.Blink = &made->Links;
	return made;
}
