/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: internet addresses as text and back. */
#include "ntdll_private.h"

typedef struct {
	BYTE bytes[4];
} ipv4;

typedef struct {
	BYTE bytes[16];
} ipv6;

static WCHAR *put_number(WCHAR *at, ULONG value, ULONG base)
{
	WCHAR digits[12];
	int count = 0;
	do
		digits[count++] = L"0123456789abcdef"[value % base];
	while (value /= base);
	while (count)
		*at++ = digits[--count];
	return at;
}

static WCHAR *put_ipv4(WCHAR *at, const BYTE *bytes)
{
	for (int index = 0; index < 4; ++index) {
		if (index)
			*at++ = '.';
		at = put_number(at, bytes[index], 10);
	}
	*at = 0;
	return at;
}

/* The form of RFC 5952: the longest run of zero words left out, and the last two as an IPv4 address where the first ones say it is one. */
static WCHAR *put_ipv6(WCHAR *at, const BYTE *bytes)
{
	USHORT words[8];
	int gap = -1, size = 1, count = 8;
	for (int index = 0; index < 8; ++index)
		words[index] = (USHORT)(bytes[index * 2] << 8 | bytes[index * 2 + 1]);
	const BOOL zeroes = !words[0] && !words[1] && !words[2] && !words[3];
	if ((zeroes && !words[4] && (!words[5] || words[5] == 0xffff) && words[6]) || (zeroes && words[4] == 0xffff && !words[5]) ||
		(!(words[4] & 0xfdff) && words[5] == 0x5efe))
		count = 6;
	for (int index = 0; index < count; ++index) {
		int run = 0;
		while (index + run < count && !words[index + run])
			++run;
		if (run > size) {
			gap = index;
			size = run;
		}
	}
	for (int index = 0; index < count; ++index) {
		if (index == gap) {
			*at++ = ':';
			if (index + size == count)
				*at++ = ':';
			index += size - 1;
			continue;
		}
		if (index)
			*at++ = ':';
		at = put_number(at, words[index], 16);
	}
	if (count == 6) {
		if (at[-1] != ':')
			*at++ = ':';
		at = put_ipv4(at, bytes + 12);
	}
	*at = 0;
	return at;
}

static char *narrow(char *target, const WCHAR *text)
{
	while ((*target = (char)*text++))
		++target;
	return target;
}

NATIVE(WCHAR *) RtlIpv4AddressToStringW(const ipv4 *address, WCHAR *text) { return put_ipv4(text, address->bytes); }
NATIVE(WCHAR *) RtlIpv6AddressToStringW(const ipv6 *address, WCHAR *text) { return put_ipv6(text, address->bytes); }

NATIVE(char *) RtlIpv4AddressToStringA(const ipv4 *address, char *text)
{
	WCHAR wide[16];
	put_ipv4(wide, address->bytes);
	return narrow(text, wide);
}

NATIVE(char *) RtlIpv6AddressToStringA(const ipv6 *address, char *text)
{
	WCHAR wide[48];
	put_ipv6(wide, address->bytes);
	return narrow(text, wide);
}

/* With a port, in network order, after the address; the size is characters and answers those written, the terminator included. */
NATIVE(NTSTATUS) RtlIpv4AddressToStringExW(const ipv4 *address, USHORT port, WCHAR *text, ULONG *size)
{
	WCHAR wide[24];
	if (!address || !text || !size)
		return STATUS_INVALID_PARAMETER;
	WCHAR *end = put_ipv4(wide, address->bytes);
	if (port) {
		*end++ = ':';
		end = put_number(end, (USHORT)(port << 8 | port >> 8), 10);
		*end = 0;
	}
	const ULONG needed = (ULONG)(end - wide) + 1, room = *size;
	*size = needed;
	if (needed > room)
		return STATUS_INVALID_PARAMETER;
	CopyMemory(text, wide, needed * sizeof(WCHAR));
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) RtlIpv4AddressToStringExA(const ipv4 *address, USHORT port, char *text, ULONG *size)
{
	WCHAR wide[24];
	ULONG count = ARRAYSIZE(wide);
	if (!address || !text || !size)
		return STATUS_INVALID_PARAMETER;
	RtlIpv4AddressToStringExW(address, port, wide, &count);
	const ULONG room = *size;
	*size = count;
	if (count > room)
		return STATUS_INVALID_PARAMETER;
	narrow(text, wide);
	return STATUS_SUCCESS;
}

/* A number in decimal, octal after 0 or hexadecimal after 0x, as C writes them; FALSE without a digit. */
static BOOL get_number(const WCHAR **at, BOOL decimal, ULONGLONG *value)
{
	ULONG base = 10;
	int digits = 0;
	*value = 0;
	if (!decimal && **at == '0') {
		const BOOL hexadecimal = (*at)[1] == 'x' || (*at)[1] == 'X';
		base = hexadecimal ? 16 : 8;
		*at += hexadecimal ? 2 : 0;
	}
	for (;; ++*at, ++digits) {
		const WCHAR character = upper_character(**at);
		const ULONG digit = character >= '0' && character <= '9' ? character - '0' : character >= 'A' && character <= 'F' ? character - 'A' + 10 : 16;
		if (digit >= base)
			return digits != 0;
		if ((*value = *value * base + digit) > 0xffffffffULL)
			return FALSE;
	}
}

/* An address of one to four numbers, the last of which fills the bytes that are left, or strictly four decimal ones. */
static NTSTATUS get_ipv4(const WCHAR **at, BOOLEAN strict, BYTE *bytes)
{
	ULONGLONG parts[4];
	int count = 0;
	do {
		if (count == 4 || !get_number(at, strict, &parts[count]))
			return STATUS_INVALID_PARAMETER;
		++count;
	} while (**at == '.' && count < 4 && ++*at);
	if (strict && count != 4)
		return STATUS_INVALID_PARAMETER;
	ULONG address = 0;
	for (int index = 0; index < count - 1; ++index) {
		if (parts[index] > 255)
			return STATUS_INVALID_PARAMETER;
		address |= (ULONG)parts[index] << (24 - 8 * index);
	}
	if (parts[count - 1] > 0xffffffffULL >> 8 * (count - 1))
		return STATUS_INVALID_PARAMETER;
	address |= (ULONG)parts[count - 1];
	for (int index = 0; index < 4; ++index)
		bytes[index] = (BYTE)(address >> (24 - 8 * index));
	return STATUS_SUCCESS;
}

static void widen(WCHAR *wide, const char *text, int room)
{
	int index = 0;
	for (; index < room - 1 && text[index]; ++index)
		wide[index] = (BYTE)text[index];
	wide[index] = 0;
}
