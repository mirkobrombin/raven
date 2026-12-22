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
