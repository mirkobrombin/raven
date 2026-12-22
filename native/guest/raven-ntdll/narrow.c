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

NATIVE(BOOLEAN) RtlPrefixString(const ANSI_STRING *prefix, const ANSI_STRING *text, BOOLEAN ignore_case)
{
	ANSI_STRING start = *text;
	start.Length = min(prefix->Length, text->Length);
	return RtlEqualString(prefix, &start, ignore_case);
}

/* Bytes of a code page as UTF-16, as many characters as fit in `size` bytes; `*used` is the bytes written. */
static NTSTATUS widen(UINT page, WCHAR *target, ULONG size, ULONG *used, const char *source, ULONG length)
{
	const int room = (int)(size / sizeof(WCHAR));
	int count = length ? MultiByteToWideChar(page, 0, source, (int)length, NULL, 0) : 0;
	if (count <= room) {
		MultiByteToWideChar(page, 0, source, (int)length, target, room);
	} else {
		WCHAR *whole = allocate((SIZE_T)count * sizeof(WCHAR));
		if (!whole)
			return STATUS_NO_MEMORY;
		MultiByteToWideChar(page, 0, source, (int)length, whole, count);
		count = room;
		CopyMemory(target, whole, (SIZE_T)count * sizeof(WCHAR));
		release(whole);
	}
	if (used)
		*used = (ULONG)count * sizeof(WCHAR);
	return STATUS_SUCCESS;
}

/* UTF-16 as bytes of a code page, in upper case when asked; the lengths are bytes. */
static NTSTATUS narrow(UINT page, BOOL upper, char *target, ULONG size, ULONG *used, const WCHAR *source, ULONG length)
{
	const int characters = (int)(length / sizeof(WCHAR));
	WCHAR *changed = NULL;
	if (upper) {
		if (!(changed = allocate(length + 1)))
			return STATUS_NO_MEMORY;
		for (int index = 0; index < characters; ++index)
			changed[index] = upper_character(source[index]);
		source = changed;
	}
	ULONG count = characters ? (ULONG)WideCharToMultiByte(page, 0, source, characters, NULL, 0, NULL, NULL) : 0;
	NTSTATUS status = STATUS_SUCCESS;
	if (count <= size) {
		WideCharToMultiByte(page, 0, source, characters, target, (int)size, NULL, NULL);
	} else {
		char *whole = allocate(count);
		if (whole) {
			WideCharToMultiByte(page, 0, source, characters, whole, (int)count, NULL, NULL);
			CopyMemory(target, whole, size);
			release(whole);
		} else {
			status = STATUS_NO_MEMORY;
		}
		count = size;
	}
	release(changed);
	if (used)
		*used = count;
	return status;
}

static ULONG wide_size(UINT page, const ANSI_STRING *text)
{
	return text->Length ? (ULONG)MultiByteToWideChar(page, 0, text->Buffer, text->Length, NULL, 0) * sizeof(WCHAR) : 0;
}

static ULONG narrow_size(UINT page, const UNICODE_STRING *text)
{
	return text->Length ? (ULONG)WideCharToMultiByte(page, 0, text->Buffer, text->Length / sizeof(WCHAR), NULL, 0, NULL, NULL) : 0;
}

static NTSTATUS widen_string(UINT page, UNICODE_STRING *target, const ANSI_STRING *source, BOOLEAN make)
{
	const ULONG size = wide_size(page, source);
	if (size + sizeof(WCHAR) > 0xffff)
		return STATUS_INVALID_PARAMETER_2;
	if (make) {
		target->MaximumLength = (USHORT)(size + sizeof(WCHAR));
		if (!(target->Buffer = allocate(size + sizeof(WCHAR))))
			return STATUS_NO_MEMORY;
	} else if (size + sizeof(WCHAR) > target->MaximumLength) {
		return STATUS_BUFFER_OVERFLOW;
	}
	target->Length = (USHORT)size;
	const NTSTATUS status = widen(page, target->Buffer, size, NULL, source->Buffer, source->Length);
	target->Buffer[size / sizeof(WCHAR)] = 0;
	return status;
}

/* What does not fit is cut, with room kept for the terminator when the string has one. */
static NTSTATUS narrow_string(UINT page, BOOL upper, BOOL terminated, ANSI_STRING *target, const UNICODE_STRING *source, BOOLEAN make)
{
	ULONG size = narrow_size(page, source);
	NTSTATUS status = STATUS_SUCCESS;
	if (size + terminated > 0xffff)
		return STATUS_INVALID_PARAMETER_2;
	if (make) {
		target->MaximumLength = (USHORT)(size + terminated);
		if (!(target->Buffer = allocate(size + 1)))
			return STATUS_NO_MEMORY;
	} else if (size + terminated > target->MaximumLength) {
		if (!target->MaximumLength)
			return STATUS_BUFFER_OVERFLOW;
		size = target->MaximumLength - terminated;
		status = STATUS_BUFFER_OVERFLOW;
	}
	target->Length = (USHORT)size;
	const NTSTATUS result = narrow(page, upper, target->Buffer, size, NULL, source->Buffer, source->Length);
	if (terminated)
		target->Buffer[size] = 0;
	return NT_SUCCESS(result) ? status : result;
}

NATIVE(NTSTATUS) RtlAnsiStringToUnicodeString(UNICODE_STRING *target, const ANSI_STRING *source, BOOLEAN make)
{
	return widen_string(CP_ACP, target, source, make);
}

NATIVE(NTSTATUS) RtlOemStringToUnicodeString(UNICODE_STRING *target, const ANSI_STRING *source, BOOLEAN make)
{
	return widen_string(CP_OEMCP, target, source, make);
}

NATIVE(NTSTATUS) RtlUnicodeStringToAnsiString(ANSI_STRING *target, const UNICODE_STRING *source, BOOLEAN make)
{
	return narrow_string(CP_ACP, FALSE, TRUE, target, source, make);
}

NATIVE(NTSTATUS) RtlUnicodeStringToOemString(ANSI_STRING *target, const UNICODE_STRING *source, BOOLEAN make)
{
	return narrow_string(CP_OEMCP, FALSE, TRUE, target, source, make);
}

NATIVE(NTSTATUS) RtlUpcaseUnicodeStringToAnsiString(ANSI_STRING *target, const UNICODE_STRING *source, BOOLEAN make)
{
	return narrow_string(CP_ACP, TRUE, TRUE, target, source, make);
}

NATIVE(NTSTATUS) RtlUpcaseUnicodeStringToOemString(ANSI_STRING *target, const UNICODE_STRING *source, BOOLEAN make)
{
	return narrow_string(CP_OEMCP, TRUE, TRUE, target, source, make);
}

NATIVE(NTSTATUS) RtlUpcaseUnicodeStringToCountedOemString(ANSI_STRING *target, const UNICODE_STRING *source, BOOLEAN make)
{
	return narrow_string(CP_OEMCP, TRUE, FALSE, target, source, make);
}

/* The sizes count the terminator. */
NATIVE(ULONG) RtlAnsiStringToUnicodeSize(const ANSI_STRING *text)
{
	return wide_size(CP_ACP, text) + sizeof(WCHAR);
}

NATIVE(ULONG) RtlxAnsiStringToUnicodeSize(const ANSI_STRING *text)
{
	return RtlAnsiStringToUnicodeSize(text);
}

NATIVE(ULONG) RtlOemStringToUnicodeSize(const ANSI_STRING *text)
{
	return wide_size(CP_OEMCP, text) + sizeof(WCHAR);
}

NATIVE(ULONG) RtlxOemStringToUnicodeSize(const ANSI_STRING *text)
{
	return RtlOemStringToUnicodeSize(text);
}

NATIVE(ULONG) RtlUnicodeStringToAnsiSize(const UNICODE_STRING *text)
{
	return narrow_size(CP_ACP, text) + 1;
}

NATIVE(ULONG) RtlxUnicodeStringToAnsiSize(const UNICODE_STRING *text)
{
	return RtlUnicodeStringToAnsiSize(text);
}

NATIVE(ULONG) RtlUnicodeStringToOemSize(const UNICODE_STRING *text)
{
	return narrow_size(CP_OEMCP, text) + 1;
}
