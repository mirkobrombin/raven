/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: the end of a resource update, which lays the resources out and writes the executable file again. */
#include "resource_update.h"

static DWORD aligned(DWORD value, DWORD step)
{
	return (value + step - 1) / step * step;
}

/* The number of entries from `start` on that share the first `levels` keys, and of different keys at the next level among them. */
static SIZE_T run_of(const update *file, SIZE_T start, int levels)
{
	SIZE_T end = start;
	while (end < file->count) {
		for (int level = 0; level < levels; ++level)
			if (compare_keys(&file->list[start].keys[level], &file->list[end].keys[level]))
				return end - start;
		++end;
	}
	return end - start;
}

typedef struct {
	BYTE *bytes;
	/* Where the next directory, name, data entry and data go. */
	DWORD directory, text, entry, data, address;
} layout;

/* Writes the directory for the resources from `start` on that share `level` keys, then those below it; answers its offset. */
static DWORD write_level(const update *file, layout *out, SIZE_T start, SIZE_T count, int level)
{
	const DWORD offset = out->directory;
	IMAGE_RESOURCE_DIRECTORY *directory = (IMAGE_RESOURCE_DIRECTORY *)(out->bytes + offset);
	IMAGE_RESOURCE_DIRECTORY_ENTRY *entry = (IMAGE_RESOURCE_DIRECTORY_ENTRY *)(directory + 1);
	SIZE_T run;
	for (SIZE_T at = start; at < start + count; at += run) {
		run = run_of(file, at, level + 1);
		if (file->list[at].keys[level].text)
			++directory->NumberOfNamedEntries;
		else
			++directory->NumberOfIdEntries;
	}
	out->directory += sizeof *directory + (directory->NumberOfNamedEntries + directory->NumberOfIdEntries) * sizeof *entry;
	for (SIZE_T at = start; at < start + count; at += run, ++entry) {
		const resource *item = &file->list[at];
		run = run_of(file, at, level + 1);
		entry->Name = item->keys[level].number;
		if (item->keys[level].text) {
			const DWORD length = lstrlenW(item->keys[level].text);
			entry->Name = IMAGE_RESOURCE_NAME_IS_STRING | out->text;
			*(WORD *)(out->bytes + out->text) = (WORD)length;
			CopyMemory(out->bytes + out->text + sizeof(WORD), item->keys[level].text, length * sizeof(WCHAR));
			out->text += (length + 1) * sizeof(WCHAR);
		}
		if (level < 2) {
			entry->OffsetToData = IMAGE_RESOURCE_DATA_IS_DIRECTORY | write_level(file, out, at, run, level + 1);
			continue;
		}
		entry->OffsetToData = out->entry;
		*(IMAGE_RESOURCE_DATA_ENTRY *)(out->bytes + out->entry) = (IMAGE_RESOURCE_DATA_ENTRY){out->address + out->data, item->size, item->page, 0};
		out->entry += sizeof(IMAGE_RESOURCE_DATA_ENTRY);
		CopyMemory(out->bytes + out->data, item->data, item->size);
		out->data += aligned(item->size, 8);
	}
	return offset;
}

/* The content of the resource section when it starts at `address`: directories, names, data entries and data. */
static BYTE *lay_out(const update *file, DWORD address, DWORD *size)
{
	DWORD directories = sizeof(IMAGE_RESOURCE_DIRECTORY), text = 0, data = 0;
	for (SIZE_T at = 0; at < file->count; ++at) {
		const resource *item = &file->list[at];
		for (int level = 0; level < 3; ++level) {
			BOOL first = !at;
			for (int above = 0; above <= level && !first; ++above)
				first = compare_keys(&item->keys[above], &file->list[at - 1].keys[above]) != 0;
			if (!first)
				continue;
			directories += sizeof(IMAGE_RESOURCE_DIRECTORY_ENTRY) + (level < 2 ? sizeof(IMAGE_RESOURCE_DIRECTORY) : 0);
			text += item->keys[level].text ? (lstrlenW(item->keys[level].text) + 1) * sizeof(WCHAR) : 0;
		}
		data += aligned(item->size, 8);
	}
	layout out = {.text = directories, .entry = aligned(directories + text, 8), .address = address};
	out.data = out.entry + (DWORD)file->count * sizeof(IMAGE_RESOURCE_DATA_ENTRY);
	*size = out.data + data;
	if ((out.bytes = allocate(*size)))
		write_level(file, &out, 0, file->count, 0);
	return out.bytes;
}

/* Whether only the relocations come after a section in the image, which the header alone points to. */
static BOOL only_relocations_after(const image *file, int place)
{
	const int relocations = section_at(file, file->directories[IMAGE_DIRECTORY_ENTRY_BASERELOC].VirtualAddress);
	for (int index = 0; index < file->header->NumberOfSections; ++index)
		if (index != place && index != relocations && file->sections[index].VirtualAddress > file->sections[place].VirtualAddress)
			return FALSE;
	return TRUE;
}

/* Finds or makes the section for the resources, whose size in the image is `size`. The header of one that is made follows the others. */
static int place_section(image *file, DWORD size)
{
	const DWORD step = file->optional->SectionAlignment;
	const int place = section_at(file, file->directories[IMAGE_DIRECTORY_ENTRY_RESOURCE].VirtualAddress);
	IMAGE_SECTION_HEADER *section = place < 0 ? NULL : &file->sections[place];
	if (section && file->directories[IMAGE_DIRECTORY_ENTRY_RESOURCE].VirtualAddress == section->VirtualAddress) {
		const DWORD before = aligned(max(section->Misc.VirtualSize, section->SizeOfRawData), step);
		if (size <= before) {
			section->Misc.VirtualSize = size;
			return place;
		}
		if (only_relocations_after(file, place)) {
			const DWORD moved = aligned(size, step) - before;
			for (int index = 0; index < file->header->NumberOfSections; ++index)
				if (file->sections[index].VirtualAddress > section->VirtualAddress) {
					file->sections[index].VirtualAddress += moved;
					file->directories[IMAGE_DIRECTORY_ENTRY_BASERELOC].VirtualAddress += moved;
				}
			section->Misc.VirtualSize = size;
			return place;
		}
	}
	const int count = file->header->NumberOfSections;
	const BYTE *end = (const BYTE *)(file->sections + count + 1);
	if (end > file->bytes + file->optional->SizeOfHeaders)
		return -1;
	/* A bound import list right after the headers would be overwritten: it only saves time, so the image goes without. */
	file->directories[IMAGE_DIRECTORY_ENTRY_BOUND_IMPORT] = (IMAGE_DATA_DIRECTORY){0};
	DWORD address = step;
	for (int index = 0; index < count; ++index)
		address = max(address, aligned(file->sections[index].VirtualAddress + max(file->sections[index].Misc.VirtualSize, file->sections[index].SizeOfRawData), step));
	file->sections[count] = (IMAGE_SECTION_HEADER){.Name = ".rsrc", .Misc.VirtualSize = size, .VirtualAddress = address,
		.Characteristics = IMAGE_SCN_CNT_INITIALIZED_DATA | IMAGE_SCN_MEM_READ};
	++file->header->NumberOfSections;
	return count;
}

/* Moves what points into the file rather than into the image: `from` on, everything lies `moved` further. */
static void move_pointer(DWORD *pointer, DWORD from, DWORD moved)
{
	if (*pointer && *pointer >= from)
		*pointer += moved;
}

static void move_debug_data(image *file, DWORD from, DWORD moved)
{
	const IMAGE_DATA_DIRECTORY *debug = &file->directories[IMAGE_DIRECTORY_ENTRY_DEBUG];
	const int place = section_at(file, debug->VirtualAddress);
	if (place < 0)
		return;
	const IMAGE_SECTION_HEADER *section = &file->sections[place];
	const DWORD inside = debug->VirtualAddress - section->VirtualAddress;
	if (inside > section->SizeOfRawData || debug->Size > section->SizeOfRawData - inside)
		return;
	IMAGE_DEBUG_DIRECTORY *entry = (IMAGE_DEBUG_DIRECTORY *)(file->bytes + section->PointerToRawData + inside);
	for (DWORD count = debug->Size / sizeof *entry; count; --count, ++entry)
		move_pointer(&entry->PointerToRawData, from, moved);
}

/* The file up to `end`, the resources at `before` and the rest of the file from `after` on. */
static BOOL write_parts(const WCHAR *path, const image *file, DWORD end, DWORD before, const BYTE *resources, DWORD size, DWORD raw, DWORD after)
{
	static const BYTE nothing[512];
	const HANDLE target = CreateFileW(path, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
	DWORD count;
	if (target == INVALID_HANDLE_VALUE)
		return FALSE;
	BOOL worked = WriteFile(target, file->bytes, end, &count, NULL);
	for (DWORD gap = before - end; worked && gap; gap -= count)
		worked = WriteFile(target, nothing, min(gap, sizeof nothing), &count, NULL);
	worked = worked && WriteFile(target, resources, size, &count, NULL);
	for (DWORD gap = raw - size; worked && gap; gap -= count)
		worked = WriteFile(target, nothing, min(gap, sizeof nothing), &count, NULL);
	if (worked && after < file->size)
		worked = WriteFile(target, file->bytes + after, file->size - after, &count, NULL);
	worked = worked && SetEndOfFile(target);
	CloseHandle(target);
	return worked;
}

static BOOL write_update(const update *result)
{
	image file = {0};
	DWORD size = 0;
	BYTE *resources = lay_out(result, 0, &size);
	BOOL worked = FALSE;
	release(resources);
	if (!resources || !(file.bytes = read_file(result->path, &file.size)))
		return FALSE;
	if (!read_headers(&file)) {
		release(file.bytes);
		SetLastError(ERROR_BAD_EXE_FORMAT);
		return FALSE;
	}
	const int place = place_section(&file, size);
	if (place < 0) {
		release(file.bytes);
		SetLastError(ERROR_EXE_MARKED_INVALID);
		return FALSE;
	}
	IMAGE_SECTION_HEADER *section = &file.sections[place];
	const DWORD step = file.optional->FileAlignment, old = section->SizeOfRawData;
	/* What follows moves by whole steps of the file's alignment. */
	const DWORD raw = size > old ? old + aligned(size - old, step) : old - (old - size) / step * step;
	DWORD end = section->PointerToRawData;
	if (!old) {
		/* A new section's data follows that of the others, before whatever else the file has at its end. */
		end = file.optional->SizeOfHeaders;
		for (int index = 0; index < file.header->NumberOfSections; ++index)
			if (file.sections[index].SizeOfRawData)
				end = max(end, file.sections[index].PointerToRawData + file.sections[index].SizeOfRawData);
		section->PointerToRawData = aligned(end, step);
	}
	const DWORD before = section->PointerToRawData, from = end + old, moved = before - end + raw - old;
	/* While the sections are still where the file has them. */
	move_debug_data(&file, from, moved);
	for (int index = 0; index < file.header->NumberOfSections; ++index)
		if (index != place)
			move_pointer(&file.sections[index].PointerToRawData, from, moved);
	move_pointer(&file.header->PointerToSymbolTable, from, moved);
	move_pointer(&file.directories[IMAGE_DIRECTORY_ENTRY_SECURITY].VirtualAddress, from, moved);
	section->SizeOfRawData = raw;
	file.directories[IMAGE_DIRECTORY_ENTRY_RESOURCE] = (IMAGE_DATA_DIRECTORY){section->VirtualAddress, size};
	file.optional->SizeOfInitializedData += raw - old;
	DWORD whole = 0;
	for (int index = 0; index < file.header->NumberOfSections; ++index)
		whole = max(whole, aligned(file.sections[index].VirtualAddress + max(file.sections[index].Misc.VirtualSize, file.sections[index].SizeOfRawData),
			file.optional->SectionAlignment));
	file.optional->SizeOfImage = whole;
	file.optional->CheckSum = 0;
	if ((resources = lay_out(result, section->VirtualAddress, &size)))
		worked = write_parts(result->path, &file, end, before, resources, size, raw, from);
	release(resources);
	release(file.bytes);
	return worked;
}

NATIVE(BOOL) EndUpdateResourceW(HANDLE handle, BOOL discard)
{
	if (!handle) {
		SetLastError(ERROR_INVALID_HANDLE);
		return FALSE;
	}
	const BOOL worked = discard || write_update(handle);
	const DWORD error = GetLastError();
	free_update(handle);
	if (!worked)
		SetLastError(error);
	return worked;
}

NATIVE(BOOL) EndUpdateResourceA(HANDLE handle, BOOL discard) { return EndUpdateResourceW(handle, discard); }

static WCHAR *widened(const char *text)
{
	const int count = MultiByteToWideChar(CP_ACP, 0, text, -1, NULL, 0);
	WCHAR *wide = allocate((count + 1) * sizeof(WCHAR));
	if (wide)
		MultiByteToWideChar(CP_ACP, 0, text, -1, wide, count);
	return wide;
}

NATIVE(HANDLE) BeginUpdateResourceA(const char *path, BOOL discard)
{
	WCHAR *wide = widened(path);
	const HANDLE handle = wide ? BeginUpdateResourceW(wide, discard) : NULL;
	release(wide);
	return handle;
}

NATIVE(BOOL) UpdateResourceA(HANDLE handle, const char *type, const char *name, WORD language, void *data, DWORD size)
{
	WCHAR *wide_type = IS_INTRESOURCE(type) ? NULL : widened(type), *wide_name = IS_INTRESOURCE(name) ? NULL : widened(name);
	const BOOL worked = UpdateResourceW(handle, wide_type ? wide_type : (const WCHAR *)type, wide_name ? wide_name : (const WCHAR *)name, language, data, size);
	release(wide_type);
	release(wide_name);
	return worked;
}
