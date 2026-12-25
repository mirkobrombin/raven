/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "dbghelp.h"

/* The parts of images, and the functions programs find them with. */

BOOL image_read(const image *from, DWORD rva, void *out, DWORD size)
{
	if (!from->view) {
		SIZE_T done = 0;
		return ReadProcessMemory(from->process, (const void *)(ULONG_PTR)(from->base + rva), out, size, &done) && done == size;
	}
	DWORD offset = rva;
	const IMAGE_SECTION_HEADER *section = (const IMAGE_SECTION_HEADER *)(from->view + from->sections);
	for (WORD i = 0; i < from->section_count; ++i, ++section)
		if (rva >= section->VirtualAddress && rva - section->VirtualAddress < section->SizeOfRawData) {
			offset = rva - section->VirtualAddress + section->PointerToRawData;
			break;
		}
	if (offset > from->view_size || size > from->view_size - offset)
		return FALSE;
	memcpy(out, from->view + offset, size);
	return TRUE;
}

BOOL image_text(const image *from, DWORD rva, char *out, DWORD size)
{
	for (DWORD i = 0; i < size; ++i) {
		if (!image_read(from, rva + i, out + i, 1))
			return FALSE;
		if (!out[i])
			return TRUE;
	}
	out[size - 1] = 0;
	return TRUE;
}

BOOL image_open(image *from)
{
	IMAGE_DOS_HEADER dos;
	union {
		IMAGE_NT_HEADERS32 narrow;
		IMAGE_NT_HEADERS64 wide;
	} headers;
	from->section_count = 0;
	if (!image_read(from, 0, &dos, sizeof dos) || dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < 0 ||
		!image_read(from, (DWORD)dos.e_lfanew, &headers, sizeof headers) || headers.narrow.Signature != IMAGE_NT_SIGNATURE)
		return FALSE;
	const BOOL wide = headers.narrow.OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC;
	if (!wide && headers.narrow.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC)
		return FALSE;
	from->machine = headers.narrow.FileHeader.Machine;
	from->stamp = headers.narrow.FileHeader.TimeDateStamp;
	from->section_count = headers.narrow.FileHeader.NumberOfSections;
	from->sections = (DWORD)dos.e_lfanew + 4 + sizeof(IMAGE_FILE_HEADER) + headers.narrow.FileHeader.SizeOfOptionalHeader;
	from->size = wide ? headers.wide.OptionalHeader.SizeOfImage : headers.narrow.OptionalHeader.SizeOfImage;
	from->checksum = wide ? headers.wide.OptionalHeader.CheckSum : headers.narrow.OptionalHeader.CheckSum;
	from->preferred = wide ? headers.wide.OptionalHeader.ImageBase : headers.narrow.OptionalHeader.ImageBase;
	memcpy(from->directories, wide ? headers.wide.OptionalHeader.DataDirectory : headers.narrow.OptionalHeader.DataDirectory, sizeof from->directories);
	const DWORD count = wide ? headers.wide.OptionalHeader.NumberOfRvaAndSizes : headers.narrow.OptionalHeader.NumberOfRvaAndSizes;
	for (DWORD i = count; i < 16; ++i)
		from->directories[i].VirtualAddress = from->directories[i].Size = 0;
	return !from->view || from->sections + from->section_count * sizeof(IMAGE_SECTION_HEADER) <= from->view_size;
}

API(PIMAGE_NT_HEADERS) ImageNtHeader(void *base)
{
	const IMAGE_DOS_HEADER *dos = base;
	if (!dos || (LONG_PTR)dos == -1 || IsBadReadPtr(dos, sizeof *dos) || dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 || dos->e_lfanew >= 0x10000000) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return NULL;
	}
	IMAGE_NT_HEADERS *headers = (IMAGE_NT_HEADERS *)((BYTE *)base + dos->e_lfanew);
	if (IsBadReadPtr(headers, sizeof *headers) || headers->Signature != IMAGE_NT_SIGNATURE) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return NULL;
	}
	return headers;
}

API(PIMAGE_SECTION_HEADER) ImageRvaToSection(PIMAGE_NT_HEADERS headers, void *base, ULONG rva)
{
	IMAGE_SECTION_HEADER *section = IMAGE_FIRST_SECTION(headers);
	for (WORD i = 0; i < headers->FileHeader.NumberOfSections; ++i, ++section)
		if (rva >= section->VirtualAddress && rva - section->VirtualAddress < section->SizeOfRawData)
			return section;
	return NULL;
}
