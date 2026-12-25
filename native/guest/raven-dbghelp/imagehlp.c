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
