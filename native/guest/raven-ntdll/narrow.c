/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: counted strings of bytes in the ANSI and OEM code pages, and the ways between them, UTF-8 and UTF-16. */
#include "ntdll_private.h"

static SIZE_T length_of(const char *text)
{
	return text ? (SIZE_T)lstrlenA(text) : 0;
}

NATIVE(void) RtlInitAnsiString(ANSI_STRING *target, const char *source)
{
	const SIZE_T length = min(length_of(source), 0xfffe);
	target->Length = (USHORT)length;
	target->MaximumLength = source ? (USHORT)(length + 1) : 0;
	target->Buffer = (char *)source;
}

NATIVE(void) RtlInitString(ANSI_STRING *target, const char *source)
{
	RtlInitAnsiString(target, source);
}

NATIVE(NTSTATUS) RtlInitAnsiStringEx(ANSI_STRING *target, const char *source)
{
	if (length_of(source) > 0xfffe)
		return STATUS_NAME_TOO_LONG;
	RtlInitAnsiString(target, source);
	return STATUS_SUCCESS;
}

NATIVE(void) RtlFreeAnsiString(ANSI_STRING *text)
{
	release(text->Buffer);
	ZeroMemory(text, sizeof *text);
}

NATIVE(void) RtlFreeOemString(ANSI_STRING *text)
{
	RtlFreeAnsiString(text);
}

NATIVE(void) RtlCopyString(ANSI_STRING *target, const ANSI_STRING *source)
{
	target->Length = source ? min(source->Length, target->MaximumLength) : 0;
	if (target->Length)
		CopyMemory(target->Buffer, source->Buffer, target->Length);
}

NATIVE(NTSTATUS) RtlAppendStringToString(ANSI_STRING *target, const ANSI_STRING *source)
{
	if ((ULONG)target->Length + source->Length > target->MaximumLength)
		return STATUS_BUFFER_TOO_SMALL;
	MoveMemory(target->Buffer + target->Length, source->Buffer, source->Length);
	target->Length = (USHORT)(target->Length + source->Length);
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) RtlAppendAsciizToString(ANSI_STRING *target, const char *source)
{
	ANSI_STRING text;
	const NTSTATUS status = RtlInitAnsiStringEx(&text, source);
	return NT_SUCCESS(status) && source ? RtlAppendStringToString(target, &text) : status;
}

NATIVE(char) RtlUpperChar(char character)
{
	return character >= 'a' && character <= 'z' ? (char)(character - 32) : character;
}

NATIVE(void) RtlUpperString(ANSI_STRING *target, const ANSI_STRING *source)
{
	target->Length = min(source->Length, target->MaximumLength);
	for (USHORT index = 0; index < target->Length; ++index)
		target->Buffer[index] = RtlUpperChar(source->Buffer[index]);
}

NATIVE(LONG) RtlCompareString(const ANSI_STRING *left, const ANSI_STRING *right, BOOLEAN ignore_case)
{
	for (USHORT index = 0; index < left->Length && index < right->Length; ++index) {
		const BYTE a = (BYTE)(ignore_case ? RtlUpperChar(left->Buffer[index]) : left->Buffer[index]);
		const BYTE b = (BYTE)(ignore_case ? RtlUpperChar(right->Buffer[index]) : right->Buffer[index]);
		if (a != b)
			return a - b;
	}
	return left->Length - right->Length;
}

NATIVE(BOOLEAN) RtlEqualString(const ANSI_STRING *left, const ANSI_STRING *right, BOOLEAN ignore_case)
{
	return left->Length == right->Length && !RtlCompareString(left, right, ignore_case);
}
