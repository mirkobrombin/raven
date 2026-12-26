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

NATIVE(NTSTATUS) RtlDuplicateUnicodeString(ULONG flags, const UNICODE_STRING *source, UNICODE_STRING *target)
{
	if (!source || !target || (flags & ~(DUPLICATE_TERMINATED | DUPLICATE_EMPTY)) || flags == DUPLICATE_EMPTY || source->Length > source->MaximumLength ||
		(source->Length & 1) || (source->Length && !source->Buffer))
		return STATUS_INVALID_PARAMETER;
	/* An empty string gets a block only when the caller asks for one. */
	if (!source->Length && !(flags & DUPLICATE_EMPTY)) {
		ZeroMemory(target, sizeof *target);
		return STATUS_SUCCESS;
	}
	const SIZE_T size = source->Length + (flags & DUPLICATE_TERMINATED ? sizeof(WCHAR) : 0);
	if (size > 0xffff)
		return STATUS_NAME_TOO_LONG;
	WCHAR *copy = allocate(size);
	if (!copy)
		return STATUS_NO_MEMORY;
	CopyMemory(copy, source->Buffer, source->Length);
	target->Length = source->Length;
	target->MaximumLength = (USHORT)size;
	target->Buffer = copy;
	return STATUS_SUCCESS;
}

static NTSTATUS append(UNICODE_STRING *target, const WCHAR *text, SIZE_T size)
{
	const SIZE_T length = target->Length + size;
	if (length > target->MaximumLength)
		return STATUS_BUFFER_TOO_SMALL;
	MoveMemory((char *)target->Buffer + target->Length, text, size);
	target->Length = (USHORT)length;
	if (length + sizeof(WCHAR) <= target->MaximumLength)
		target->Buffer[length / sizeof(WCHAR)] = 0;
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) RtlAppendUnicodeStringToString(UNICODE_STRING *target, const UNICODE_STRING *source)
{
	return source->Length ? append(target, source->Buffer, source->Length) : STATUS_SUCCESS;
}

NATIVE(NTSTATUS) RtlAppendUnicodeToString(UNICODE_STRING *target, const WCHAR *source)
{
	return source ? append(target, source, (SIZE_T)lstrlenW(source) * sizeof(WCHAR)) : STATUS_SUCCESS;
}

NATIVE(WCHAR) RtlDowncaseUnicodeChar(WCHAR character)
{
	if (character < 0x80)
		return character >= 'A' && character <= 'Z' ? character + 32 : character;
	return case_table(LCMAP_LOWERCASE)[character];
}

static NTSTATUS change_case(UNICODE_STRING *target, const UNICODE_STRING *source, BOOLEAN make, BOOL upper)
{
	if (make) {
		target->MaximumLength = source->Length;
		if (!(target->Buffer = allocate(source->Length ? source->Length : 1)))
			return STATUS_NO_MEMORY;
	} else if (source->Length > target->MaximumLength) {
		return STATUS_BUFFER_OVERFLOW;
	}
	for (USHORT index = 0; index < source->Length / sizeof(WCHAR); ++index)
		target->Buffer[index] = upper ? folded(source->Buffer[index], TRUE) : RtlDowncaseUnicodeChar(source->Buffer[index]);
	target->Length = source->Length;
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) RtlUpcaseUnicodeString(UNICODE_STRING *target, const UNICODE_STRING *source, BOOLEAN make)
{
	return change_case(target, source, make, TRUE);
}

NATIVE(NTSTATUS) RtlDowncaseUnicodeString(UNICODE_STRING *target, const UNICODE_STRING *source, BOOLEAN make)
{
	return change_case(target, source, make, FALSE);
}

/* The lengths are numbers of characters. */
NATIVE(LONG) RtlCompareUnicodeStrings(const WCHAR *left, SIZE_T left_length, const WCHAR *right, SIZE_T right_length, BOOLEAN ignore_case)
{
	for (SIZE_T index = 0; index < left_length && index < right_length; ++index) {
		const LONG difference = folded(left[index], ignore_case) - folded(right[index], ignore_case);
		if (difference)
			return difference;
	}
	return (LONG)(left_length - right_length);
}

#define HASH_DEFAULT 0
#define HASH_X65599 1

NATIVE(NTSTATUS) RtlHashUnicodeString(const UNICODE_STRING *text, BOOLEAN ignore_case, ULONG algorithm, ULONG *hash)
{
	if (!text || !hash)
		return STATUS_INVALID_PARAMETER;
	if (algorithm != HASH_DEFAULT && algorithm != HASH_X65599)
		return STATUS_INVALID_PARAMETER;
	*hash = 0;
	for (USHORT index = 0; index < text->Length / sizeof(WCHAR); ++index)
		*hash = *hash * 65599 + folded(text->Buffer[index], ignore_case);
	return STATUS_SUCCESS;
}

#define FIND_FROM_END 1
#define FIND_OTHERS 2
#define FIND_ANY_CASE 4

/* The place of the first character that is in a set, or is not: the offset past it from the start, or its own from the end. */
NATIVE(NTSTATUS) RtlFindCharInUnicodeString(ULONG flags, const UNICODE_STRING *text, const UNICODE_STRING *set, USHORT *position)
{
	const int count = text->Length / sizeof(WCHAR), members = set->Length / sizeof(WCHAR);
	*position = 0;
	if (flags & ~(FIND_FROM_END | FIND_OTHERS | FIND_ANY_CASE))
		return STATUS_INVALID_PARAMETER;
	for (int step = 0; step < count; ++step) {
		const int at = flags & FIND_FROM_END ? count - 1 - step : step;
		const WCHAR wanted = folded(text->Buffer[at], (flags & FIND_ANY_CASE) != 0);
		int member = 0;
		while (member < members && folded(set->Buffer[member], (flags & FIND_ANY_CASE) != 0) != wanted)
			++member;
		if ((member < members) == !(flags & FIND_OTHERS)) {
			*position = (USHORT)((flags & FIND_FROM_END ? at : at + 1) * sizeof(WCHAR));
			return STATUS_SUCCESS;
		}
	}
	return STATUS_NOT_FOUND;
}

/* Unlike the wide form, a text that is too long leaves an empty one. */
NATIVE(NTSTATUS) RtlInitStringEx(ANSI_STRING *target, const char *source)
{
	const SIZE_T length = source ? lstrlenA(source) : 0;
	const BOOL fits = length < 0xffff;
	target->Length = fits ? (USHORT)length : 0;
	target->MaximumLength = source && fits ? (USHORT)(length + 1) : 0;
	target->Buffer = fits ? (char *)source : NULL;
	return fits ? STATUS_SUCCESS : STATUS_NAME_TOO_LONG;
}

NATIVE(NTSTATUS) RtlInitUTF8StringEx(ANSI_STRING *target, const char *source) { return RtlInitStringEx(target, source); }

/* A longer text is taken as far as the lengths can say. */
NATIVE(void) RtlInitUTF8String(ANSI_STRING *target, const char *source)
{
	const SIZE_T length = source ? min((SIZE_T)lstrlenA(source), 0xfffe) : 0;
	target->Length = (USHORT)length;
	target->MaximumLength = source ? (USHORT)(length + 1) : 0;
	target->Buffer = (char *)source;
}

/* Whether the last part of a path has a wildcard, those of DOS included. */
NATIVE(BOOLEAN) RtlDoesNameContainWildCards(const UNICODE_STRING *name)
{
	for (int at = name->Length / (int)sizeof(WCHAR) - 1; at >= 0 && name->Buffer[at] != '\\'; --at)
		switch (name->Buffer[at]) {
		case '*':
		case '?':
		case '<':
		case '>':
		case '"':
			return TRUE;
		}
	return FALSE;
}

__declspec(dllimport) BOOLEAN NTAPI RtlIsNameInExpression(const UNICODE_STRING *expression, const UNICODE_STRING *name, BOOLEAN ignore_case, WCHAR *table);

/* The same as RtlIsNameInExpression for an expression that isn't in upper case yet. */
NATIVE(BOOLEAN) RtlIsNameInUnUpcasedExpression(const UNICODE_STRING *expression, const UNICODE_STRING *name, BOOLEAN ignore_case, WCHAR *table)
{
	UNICODE_STRING upper = *expression;
	if (!ignore_case || !expression->Length)
		return RtlIsNameInExpression(expression, name, ignore_case, table);
	if (!(upper.Buffer = copy_counted(expression)))
		return FALSE;
	for (int at = 0; at < upper.Length / (int)sizeof(WCHAR); ++at)
		upper.Buffer[at] = table ? table[upper.Buffer[at]] : upper_character(upper.Buffer[at]);
	const BOOLEAN matches = RtlIsNameInExpression(&upper, name, TRUE, table);
	release(upper.Buffer);
	return matches;
}

/* Where a text has another in it. */
NATIVE(WCHAR *) RtlFindUnicodeSubstring(const UNICODE_STRING *text, const UNICODE_STRING *part, BOOLEAN ignore_case)
{
	const int length = text->Length / sizeof(WCHAR), wanted = part->Length / sizeof(WCHAR);
	for (int at = 0; at + wanted <= length; ++at) {
		int same = 0;
		while (same < wanted && (text->Buffer[at + same] == part->Buffer[same] ||
			(ignore_case && upper_character(text->Buffer[at + same]) == upper_character(part->Buffer[same]))))
			++same;
		if (same == wanted)
			return text->Buffer + at;
	}
	return NULL;
}
