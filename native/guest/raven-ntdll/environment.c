/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: environment variables, of the process or of a block a program made. */
#include "ntdll_private.h"

/* The variable's entry in a block, and where one that is not there would go: entries end with a null, the block with another. */
static WCHAR *entry_of(WCHAR *block, const WCHAR *name, SIZE_T length)
{
	for (; *block; block += lstrlenW(block) + 1)
		if (CompareStringOrdinal(block, (int)min(length, (SIZE_T)lstrlenW(block)), name, (int)length, TRUE) == CSTR_EQUAL && block[length] == '=')
			return block;
	return NULL;
}

static SIZE_T block_length(const WCHAR *block)
{
	const WCHAR *at = block;
	while (*at)
		at += lstrlenW(at) + 1;
	return at - block + 1;
}

/* The lengths are characters. With a buffer too small, `*needed` counts the terminator as well. */
NATIVE(NTSTATUS) RtlQueryEnvironmentVariable(WCHAR *block, const WCHAR *name, SIZE_T length, WCHAR *value, SIZE_T room, SIZE_T *needed)
{
	const WCHAR *found = NULL;
	WCHAR *copy = NULL;
	SIZE_T count = 0;
	NTSTATUS status = STATUS_VARIABLE_NOT_FOUND;
	if (block) {
		const WCHAR *entry = entry_of(block, name, length);
		found = entry ? entry + length + 1 : NULL;
	} else if ((copy = allocate((length + 1) * sizeof(WCHAR) + 0x10000))) {
		WCHAR *held = copy + length + 1;
		CopyMemory(copy, name, length * sizeof(WCHAR));
		SetLastError(ERROR_SUCCESS);
		if (GetEnvironmentVariableW(copy, held, 0x8000) || GetLastError() == ERROR_SUCCESS)
			found = held;
	} else {
		return STATUS_NO_MEMORY;
	}
	if (found) {
		count = lstrlenW(found);
		status = count <= room && room ? STATUS_SUCCESS : STATUS_BUFFER_TOO_SMALL;
		if (NT_SUCCESS(status))
			CopyMemory(value, found, (count + (count < room)) * sizeof(WCHAR));
		else
			++count;
	}
	release(copy);
	*needed = count;
	return status;
}

NATIVE(NTSTATUS) RtlQueryEnvironmentVariable_U(WCHAR *block, const UNICODE_STRING *name, UNICODE_STRING *value)
{
	SIZE_T count;
	const NTSTATUS status = RtlQueryEnvironmentVariable(block, name->Buffer, name->Length / sizeof(WCHAR), value->Buffer, value->MaximumLength / sizeof(WCHAR),
		&count);
	if (status != STATUS_VARIABLE_NOT_FOUND)
		value->Length = (USHORT)((NT_SUCCESS(status) ? count : count - 1) * sizeof(WCHAR));
	return status;
}

/* A block that has no room for the variable is made again and the old one released. */
NATIVE(NTSTATUS) RtlSetEnvironmentVariable(WCHAR **block, const UNICODE_STRING *name, const UNICODE_STRING *value)
{
	const SIZE_T length = name->Length / sizeof(WCHAR), size = value ? value->Length / sizeof(WCHAR) : 0;
	/* Only the first character may be an equals sign, as in the variables that keep each drive's directory. */
	for (SIZE_T index = 0; index < length; ++index)
		if (!name->Buffer[index] || (index && name->Buffer[index] == '='))
			return STATUS_INVALID_PARAMETER;
	if (!length)
		return STATUS_INVALID_PARAMETER;
	if (!block) {
		WCHAR *key = copy_counted(name), *text = value ? copy_counted(value) : NULL;
		const NTSTATUS status = key && (text || !value) ? done(SetEnvironmentVariableW(key, text)) : STATUS_NO_MEMORY;
		release(key);
		release(text);
		return status;
	}
	WCHAR *entry = entry_of(*block, name->Buffer, length);
	const SIZE_T total = block_length(*block);
	if (entry) {
		const SIZE_T gone = lstrlenW(entry) + 1;
		MoveMemory(entry, entry + gone, (total - (entry - *block) - gone) * sizeof(WCHAR));
	}
	if (!value)
		return entry ? STATUS_SUCCESS : STATUS_VARIABLE_NOT_FOUND;
	const SIZE_T kept = block_length(*block);
	WCHAR *more = allocate((kept + length + size + 3) * sizeof(WCHAR));
	if (!more)
		return STATUS_NO_MEMORY;
	/* The entries stay in the order of their names. */
	WCHAR *place = *block;
	while (*place && CompareStringOrdinal(place, -1, name->Buffer, (int)length, TRUE) == CSTR_LESS_THAN)
		place += lstrlenW(place) + 1;
	const SIZE_T before = place - *block;
	CopyMemory(more, *block, before * sizeof(WCHAR));
	CopyMemory(more + before, name->Buffer, length * sizeof(WCHAR));
	more[before + length] = '=';
	CopyMemory(more + before + length + 1, value->Buffer, size * sizeof(WCHAR));
	CopyMemory(more + before + length + size + 2, place, (kept - before) * sizeof(WCHAR));
	release(*block);
	*block = more;
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) RtlCreateEnvironment(BOOLEAN inherit, WCHAR **block)
{
	WCHAR *own = inherit ? GetEnvironmentStringsW() : NULL;
	const SIZE_T length = own ? block_length(own) : 1;
	*block = allocate((length + 1) * sizeof(WCHAR));
	if (*block && own)
		CopyMemory(*block, own, length * sizeof(WCHAR));
	if (own)
		FreeEnvironmentStringsW(own);
	return *block ? STATUS_SUCCESS : STATUS_NO_MEMORY;
}

NATIVE(NTSTATUS) RtlDestroyEnvironment(WCHAR *block)
{
	release(block);
	return STATUS_SUCCESS;
}

/* Each %NAME% gives way to its value; a name nobody set stays as it is. The lengths are characters and count the terminator. */
NATIVE(NTSTATUS) RtlExpandEnvironmentStrings(WCHAR *block, const WCHAR *source, SIZE_T length, WCHAR *target, SIZE_T room, SIZE_T *needed)
{
	SIZE_T count = 0;
	WCHAR *value = allocate(0x8000 * sizeof(WCHAR));
	if (!value)
		return STATUS_NO_MEMORY;
	for (SIZE_T at = 0; at < length;) {
		const WCHAR *piece = source + at;
		SIZE_T size = 1, taken = 1;
		if (source[at] == '%') {
			SIZE_T end = at + 1, found;
			while (end < length && source[end] != '%')
				++end;
			if (end < length && NT_SUCCESS(RtlQueryEnvironmentVariable(block, source + at + 1, end - at - 1, value, 0x8000, &found))) {
				piece = value;
				size = found;
				taken = end - at + 1;
			}
		}
		if (count + size < room)
			CopyMemory(target + count, piece, size * sizeof(WCHAR));
		count += size;
		at += taken;
	}
	release(value);
	if (needed)
		*needed = count + 1;
	if (count >= room)
		return STATUS_BUFFER_TOO_SMALL;
	target[count] = 0;
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) RtlExpandEnvironmentStrings_U(WCHAR *block, const UNICODE_STRING *source, UNICODE_STRING *target, ULONG *needed)
{
	SIZE_T count = 0;
	const NTSTATUS status = RtlExpandEnvironmentStrings(block, source->Buffer, source->Length / sizeof(WCHAR), target->Buffer,
		target->MaximumLength / sizeof(WCHAR), &count);
	if (needed)
		*needed = (ULONG)(count * sizeof(WCHAR));
	if (NT_SUCCESS(status))
		target->Length = (USHORT)((count - 1) * sizeof(WCHAR));
	return status;
}
