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

/* Reads one level of the resource directory at `offset` and those below it into the list. */
static BOOL read_level(update *result, const image *file, const BYTE *base, DWORD size, DWORD offset, int level, resource_key *keys)
{
	const IMAGE_RESOURCE_DIRECTORY *directory = (const IMAGE_RESOURCE_DIRECTORY *)(base + offset);
	if (offset > size || size - offset < sizeof *directory)
		return FALSE;
	const DWORD count = directory->NumberOfNamedEntries + directory->NumberOfIdEntries;
	const IMAGE_RESOURCE_DIRECTORY_ENTRY *entries = (const IMAGE_RESOURCE_DIRECTORY_ENTRY *)(directory + 1);
	if ((size - offset - sizeof *directory) / sizeof *entries < count)
		return FALSE;
	for (DWORD index = 0; index < count; ++index) {
		const IMAGE_RESOURCE_DIRECTORY_ENTRY *entry = &entries[index];
		BOOL worked = FALSE;
		keys[level] = (resource_key){NULL, entry->Id};
		if (entry->NameIsString) {
			const DWORD place = entry->NameOffset;
			if (place > size - sizeof(WORD) || *(const WORD *)(base + place) > (size - place) / sizeof(WCHAR) - 1 ||
				!make_key(&keys[level], (const WCHAR *)(base + place) + 1, *(const WORD *)(base + place)))
				return FALSE;
		}
		if (level < 2 && entry->DataIsDirectory) {
			worked = read_level(result, file, base, size, entry->OffsetToDirectory, level + 1, keys);
		} else if (level == 2 && !entry->DataIsDirectory && entry->OffsetToData <= size - sizeof(IMAGE_RESOURCE_DATA_ENTRY)) {
			const IMAGE_RESOURCE_DATA_ENTRY *data = (const IMAGE_RESOURCE_DATA_ENTRY *)(base + entry->OffsetToData);
			const int place = section_at(file, data->OffsetToData);
			const IMAGE_SECTION_HEADER *section = place < 0 ? NULL : &file->sections[place];
			const DWORD inside = section ? data->OffsetToData - section->VirtualAddress : 0;
			resource item = {.page = data->CodePage, .size = data->Size};
			if (section && inside <= section->SizeOfRawData && data->Size <= section->SizeOfRawData - inside && (item.data = allocate(data->Size + 1))) {
				CopyMemory(item.data, file->bytes + section->PointerToRawData + inside, data->Size);
				worked = TRUE;
				for (int key = 0; key < 3 && worked; ++key)
					if (keys[key].text)
						worked = make_key(&item.keys[key], keys[key].text, lstrlenW(keys[key].text));
					else
						item.keys[key].number = keys[key].number;
				worked = worked && put_resource(result, &item);
			}
		}
		release(keys[level].text);
		keys[level].text = NULL;
		if (!worked)
			return FALSE;
	}
	return TRUE;
}

static BOOL read_resources(update *result, const image *file)
{
	const int place = section_at(file, file->directories[IMAGE_DIRECTORY_ENTRY_RESOURCE].VirtualAddress);
	resource_key keys[3] = {{0}};
	if (place < 0)
		return TRUE;
	const IMAGE_SECTION_HEADER *section = &file->sections[place];
	const DWORD inside = file->directories[IMAGE_DIRECTORY_ENTRY_RESOURCE].VirtualAddress - section->VirtualAddress;
	return inside < section->SizeOfRawData &&
		read_level(result, file, file->bytes + section->PointerToRawData + inside, section->SizeOfRawData - inside, 0, 0, keys);
}

BYTE *read_file(const WCHAR *path, DWORD *size)
{
	const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	LARGE_INTEGER length;
	BYTE *bytes = NULL;
	if (file == INVALID_HANDLE_VALUE)
		return NULL;
	if (GetFileSizeEx(file, &length) && length.QuadPart < 0x7fffffff && (bytes = allocate((SIZE_T)length.QuadPart + 1)) &&
		!ReadFile(file, bytes, (DWORD)length.QuadPart, size, NULL)) {
		release(bytes);
		bytes = NULL;
	}
	CloseHandle(file);
	return bytes;
}

void free_update(update *file)
{
	for (SIZE_T index = 0; index < file->count; ++index)
		free_resource(&file->list[index]);
	release(file->list);
	release(file->path);
	release(file);
}

NATIVE(HANDLE) BeginUpdateResourceW(const WCHAR *path, BOOL discard)
{
	image file = {0};
	update *result = NULL;
	if (!(file.bytes = read_file(path, &file.size)))
		return NULL;
	if (!read_headers(&file)) {
		SetLastError(ERROR_BAD_EXE_FORMAT);
	} else if ((result = allocate(sizeof *result)) && (result->path = allocate((lstrlenW(path) + 1) * sizeof(WCHAR)))) {
		lstrcpyW(result->path, path);
		if (!discard && !read_resources(result, &file)) {
			free_update(result);
			result = NULL;
			SetLastError(ERROR_INVALID_DATA);
		}
	}
	release(file.bytes);
	return result;
}

NATIVE(BOOL) UpdateResourceW(HANDLE handle, const WCHAR *type, const WCHAR *name, WORD language, void *data, DWORD size)
{
	update *file = handle;
	resource item = {.size = size};
	if (!file || (!data && size)) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return FALSE;
	}
	item.keys[2].number = language;
	if (!key_of(&item.keys[0], type) || !key_of(&item.keys[1], name) || (data && !(item.data = allocate(size + 1)))) {
		free_resource(&item);
		SetLastError(ERROR_NOT_ENOUGH_MEMORY);
		return FALSE;
	}
	if (data)
		CopyMemory(item.data, data, size);
	return put_resource(file, &item);
}
