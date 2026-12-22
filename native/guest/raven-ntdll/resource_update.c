/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: kernel32's calls that write resources into an executable file.
 *
 * The file's resources are read into a list, sorted as the resource directory has to be, which UpdateResource changes; the end of the
 * update lays the list out again. The section with the resources grows where it is when only the relocations come after it, as linkers
 * place it, since nothing in the program's code points there; otherwise a section is added after the last one. */
#include "resource_update.h"

int compare_keys(const resource_key *left, const resource_key *right)
{
	/* Names come before numbers. */
	if (!left->text != !right->text)
		return left->text ? -1 : 1;
	return left->text ? CompareStringOrdinal(left->text, -1, right->text, -1, FALSE) - CSTR_EQUAL : (int)left->number - right->number;
}

static int compare_resources(const resource *left, const resource *right)
{
	int order = 0;
	for (int level = 0; level < 3 && !order; ++level)
		order = compare_keys(&left->keys[level], &right->keys[level]);
	return order;
}

static BOOL make_key(resource_key *key, const WCHAR *name, SIZE_T length)
{
	if (!(key->text = allocate((length + 1) * sizeof(WCHAR))))
		return FALSE;
	for (SIZE_T index = 0; index < length; ++index)
		key->text[index] = upper_character(name[index]);
	return TRUE;
}

/* A name as the resource calls take them: a number as it is, as text after #, or a string. */
static BOOL key_of(resource_key *key, const WCHAR *name)
{
	ULONG value = 0;
	*key = (resource_key){NULL, LOWORD(name)};
	if (IS_INTRESOURCE(name))
		return TRUE;
	if (*name == '#') {
		const WCHAR *at = name + 1;
		while (*at >= '0' && *at <= '9' && value <= 0xffff)
			value = value * 10 + *at++ - '0';
		if (!*at && at > name + 1 && value <= 0xffff) {
			key->number = (WORD)value;
			return TRUE;
		}
	}
	return make_key(key, name, lstrlenW(name));
}

static void free_resource(resource *item)
{
	release(item->keys[0].text);
	release(item->keys[1].text);
	release(item->data);
}

/* Puts a resource in its place in the list, over the one of the same name when there is one; without data it only takes that one out. */
static BOOL put_resource(update *file, resource *item)
{
	SIZE_T low = 0, high = file->count;
	while (low < high) {
		const SIZE_T middle = (low + high) / 2;
		if (compare_resources(&file->list[middle], item) < 0)
			low = middle + 1;
		else
			high = middle;
	}
	const BOOL there = low < file->count && !compare_resources(&file->list[low], item);
	if (!item->data) {
		free_resource(item);
		if (!there) {
			SetLastError(ERROR_INVALID_PARAMETER);
			return FALSE;
		}
		free_resource(&file->list[low]);
		MoveMemory(&file->list[low], &file->list[low + 1], (--file->count - low) * sizeof *file->list);
		return TRUE;
	}
	if (there) {
		free_resource(&file->list[low]);
		file->list[low] = *item;
		return TRUE;
	}
	if (file->count == file->room) {
		resource *more = allocate((file->room + 256) * sizeof *more);
		if (!more) {
			free_resource(item);
			SetLastError(ERROR_NOT_ENOUGH_MEMORY);
			return FALSE;
		}
		CopyMemory(more, file->list, file->count * sizeof *more);
		release(file->list);
		file->list = more;
		file->room += 256;
	}
	MoveMemory(&file->list[low + 1], &file->list[low], (file->count++ - low) * sizeof *file->list);
	file->list[low] = *item;
	return TRUE;
}

BOOL read_headers(image *file)
{
	const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)file->bytes;
	if (file->size < sizeof *dos || dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 || (DWORD)dos->e_lfanew > file->size ||
		file->size - (DWORD)dos->e_lfanew < sizeof(IMAGE_NT_HEADERS64) || *(DWORD *)(file->bytes + dos->e_lfanew) != IMAGE_NT_SIGNATURE)
		return FALSE;
	file->header = (IMAGE_FILE_HEADER *)(file->bytes + dos->e_lfanew + 4);
	file->optional = (IMAGE_OPTIONAL_HEADER32 *)(file->header + 1);
	const BOOL wide = file->optional->Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC;
	if (!wide && file->optional->Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC)
		return FALSE;
	file->directories = wide ? ((IMAGE_OPTIONAL_HEADER64 *)file->optional)->DataDirectory : file->optional->DataDirectory;
	const DWORD directories = wide ? ((IMAGE_OPTIONAL_HEADER64 *)file->optional)->NumberOfRvaAndSizes : file->optional->NumberOfRvaAndSizes;
	file->sections = (IMAGE_SECTION_HEADER *)((BYTE *)file->optional + file->header->SizeOfOptionalHeader);
	const SIZE_T end = (BYTE *)(file->sections + file->header->NumberOfSections) - file->bytes;
	if (directories <= IMAGE_DIRECTORY_ENTRY_DEBUG || end > file->size || file->optional->SizeOfHeaders > file->size || !file->optional->FileAlignment || !file->optional->SectionAlignment)
		return FALSE;
	for (WORD index = 0; index < file->header->NumberOfSections; ++index) {
		const IMAGE_SECTION_HEADER *section = &file->sections[index];
		if (section->SizeOfRawData && (section->PointerToRawData > file->size || section->SizeOfRawData > file->size - section->PointerToRawData))
			return FALSE;
	}
	return TRUE;
}

int section_at(const image *file, DWORD address)
{
	for (int index = 0; address && index < file->header->NumberOfSections; ++index) {
		const IMAGE_SECTION_HEADER *section = &file->sections[index];
		if (address >= section->VirtualAddress && address - section->VirtualAddress < max(section->Misc.VirtualSize, section->SizeOfRawData))
			return index;
	}
	return -1;
}
