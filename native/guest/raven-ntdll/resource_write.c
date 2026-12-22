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
