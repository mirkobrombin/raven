/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: counted strings of 16-bit characters. The blocks they own come from the process heap. */
#include "ntdll_private.h"

#define LONGEST 0xfffc

/* Every character's upper or lower case, made once: the comparisons look at one character at a time. */
static const WCHAR *case_table(DWORD kind)
{
	static WCHAR *tables[2];
	WCHAR **slot = &tables[kind == LCMAP_LOWERCASE];
	if (*slot)
		return *slot;
	WCHAR *plain = allocate(0x10000 * sizeof(WCHAR)), *mapped = allocate(0x10000 * sizeof(WCHAR));
	if (!plain || !mapped)
		RaiseException((DWORD)STATUS_NO_MEMORY, 0, 0, NULL);
	for (ULONG character = 0; character < 0x10000; ++character)
		plain[character] = (WCHAR)character;
	/* Surrogates stand for themselves: only pairs of them have a case. */
	CopyMemory(mapped, plain, 0x10000 * sizeof(WCHAR));
	LCMapStringW(LOCALE_INVARIANT, kind, plain + 1, 0xd7ff, mapped + 1, 0xd7ff);
	LCMapStringW(LOCALE_INVARIANT, kind, plain + 0xe000, 0x2000, mapped + 0xe000, 0x2000);
	release(plain);
	if (InterlockedCompareExchangePointer((void **)slot, mapped, NULL))
		release(mapped);
	return *slot;
}

WCHAR upper_character(WCHAR character)
{
	if (character < 0x80)
		return character >= 'a' && character <= 'z' ? character - 32 : character;
	return case_table(LCMAP_UPPERCASE)[character];
}

static WCHAR folded(WCHAR character, BOOLEAN ignore_case)
{
	return ignore_case ? upper_character(character) : character;
}

WCHAR *copy_counted(const UNICODE_STRING *text)
{
	WCHAR *copy = allocate(text->Length + sizeof(WCHAR));
	if (copy)
		CopyMemory(copy, text->Buffer, text->Length);
	return copy;
}

NATIVE(NTSTATUS) RtlInitUnicodeStringEx(UNICODE_STRING *target, const WCHAR *source)
{
	const SIZE_T size = source ? (SIZE_T)lstrlenW(source) * sizeof(WCHAR) : 0;
	if (size > LONGEST)
		return STATUS_NAME_TOO_LONG;
	target->Length = (USHORT)size;
	target->MaximumLength = source ? (USHORT)(size + sizeof(WCHAR)) : 0;
	target->Buffer = (WCHAR *)source;
	return STATUS_SUCCESS;
}

NATIVE(BOOLEAN) RtlCreateUnicodeString(UNICODE_STRING *target, const WCHAR *source)
{
	const SIZE_T size = ((SIZE_T)lstrlenW(source) + 1) * sizeof(WCHAR);
	if (size > LONGEST || !(target->Buffer = allocate(size)))
		return FALSE;
	CopyMemory(target->Buffer, source, size);
	target->Length = (USHORT)(size - sizeof(WCHAR));
	target->MaximumLength = (USHORT)size;
	return TRUE;
}

NATIVE(void) RtlEraseUnicodeString(UNICODE_STRING *text)
{
	if (text->Buffer)
		ZeroMemory(text->Buffer, text->MaximumLength);
	text->Length = 0;
}

#define DUPLICATE_TERMINATED 1
#define DUPLICATE_EMPTY 2
