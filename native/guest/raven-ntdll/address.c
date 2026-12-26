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

NATIVE(NTSTATUS) RtlIpv4StringToAddressW(const WCHAR *text, BOOLEAN strict, const WCHAR **end, ipv4 *address)
{
	const WCHAR *at = text;
	const NTSTATUS status = get_ipv4(&at, strict, address->bytes);
	*end = at;
	return status;
}

NATIVE(NTSTATUS) RtlIpv4StringToAddressA(const char *text, BOOLEAN strict, const char **end, ipv4 *address)
{
	WCHAR wide[80];
	const WCHAR *at = wide;
	widen(wide, text, ARRAYSIZE(wide));
	const NTSTATUS status = get_ipv4(&at, strict, address->bytes);
	*end = text + (at - wide);
	return status;
}

/* The whole text is the address with an optional port, answered in network order. */
NATIVE(NTSTATUS) RtlIpv4StringToAddressExW(const WCHAR *text, BOOLEAN strict, ipv4 *address, USHORT *port)
{
	ULONGLONG value = 0;
	if (!text || !address || !port)
		return STATUS_INVALID_PARAMETER;
	const NTSTATUS status = get_ipv4(&text, strict, address->bytes);
	if (!NT_SUCCESS(status))
		return status;
	if (*text == ':') {
		++text;
		if (!get_number(&text, FALSE, &value) || !value || value > 0xffff)
			return STATUS_INVALID_PARAMETER;
	}
	if (*text)
		return STATUS_INVALID_PARAMETER;
	*port = (USHORT)(value << 8 | value >> 8);
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) RtlIpv4StringToAddressExA(const char *text, BOOLEAN strict, ipv4 *address, USHORT *port)
{
	WCHAR wide[80];
	if (!text)
		return STATUS_INVALID_PARAMETER;
	widen(wide, text, ARRAYSIZE(wide));
	return RtlIpv4StringToAddressExW(wide, strict, address, port);
}

__declspec(dllimport) NTSTATUS NTAPI RtlIpv6AddressToStringExW(const ipv6 *address, ULONG scope, USHORT port, WCHAR *text, ULONG *size);

/* An address, or with a port one in brackets: [address%scope]:port. */
NATIVE(NTSTATUS) RtlIpv6AddressToStringExA(const ipv6 *address, ULONG scope, USHORT port, char *text, ULONG *size)
{
	WCHAR wide[80];
	ULONG count = ARRAYSIZE(wide);
	if (!address || !text || !size)
		return STATUS_INVALID_PARAMETER;
	const NTSTATUS status = RtlIpv6AddressToStringExW(address, scope, port, wide, &count);
	if (!NT_SUCCESS(status))
		return status;
	const ULONG room = *size;
	*size = count;
	if (count > room)
		return STATUS_INVALID_PARAMETER;
	narrow(text, wide);
	return STATUS_SUCCESS;
}

/* Up to four hexadecimal digits; the count of digits, of which more than four are one too many. */
static int get_group(const WCHAR **at, USHORT *value)
{
	int digits = 0;
	*value = 0;
	for (; digits < 5; ++*at, ++digits) {
		const WCHAR character = upper_character(**at);
		const int digit = character >= '0' && character <= '9' ? character - '0' : character >= 'A' && character <= 'F' ? character - 'A' + 10 : -1;
		if (digit < 0)
			break;
		*value = (USHORT)(*value << 4 | digit);
	}
	return digits;
}

/* Windows reads a group as C does, so that one written 0x1 counts as 1, though the text ends before the x. */
static USHORT after_prefix(const WCHAR *at)
{
	ULONG value = 0;
	for (;; ++at) {
		const WCHAR character = upper_character(*at);
		if (character >= '0' && character <= '9')
			value = value << 4 | (character - '0');
		else if (character >= 'A' && character <= 'F')
			value = value << 4 | (character - 'A' + 10);
		else
			return (USHORT)value;
	}
}

#define IPV6_GROUPS 8

/*
 * Eight groups between colons, of which one run of zeros may be left out, and the last two may be an address of version 4. What follows a
 * whole address is left to the caller. A group with too many digits tells no place.
 */
NATIVE(NTSTATUS) RtlIpv6StringToAddressW(const WCHAR *text, const WCHAR **end, ipv6 *address)
{
	BYTE bytes[IPV6_GROUPS * 2] = {0};
	const WCHAR *at = text;
	int count = 0, gap = -1;
	if (at[0] == ':' && at[1] == ':') {
		at += 2;
		gap = 0;
	}
	while (count < IPV6_GROUPS) {
		const WCHAR *const start = at;
		USHORT value;
		const int digits = get_group(&at, &value);
		if (digits == 1 && !value && upper_character(*at) == 'X')
			value = after_prefix(at + 1);
		if (digits > 4)
			return STATUS_INVALID_PARAMETER;
		if (!digits)
			break;
		if (*at == '.' && count <= IPV6_GROUPS - 2) {
			at = start;
			const NTSTATUS status = get_ipv4(&at, TRUE, bytes + count * 2);
			if (!NT_SUCCESS(status)) {
				*end = at;
				return status;
			}
			count += 2;
			break;
		}
		bytes[count * 2] = (BYTE)(value >> 8);
		bytes[count * 2 + 1] = (BYTE)value;
		if (++count == IPV6_GROUPS || *at != ':')
			break;
		if (at[1] == ':') {
			if (gap >= 0)
				break;
			at += 2;
			gap = count;
		} else {
			++at;
		}
	}
	*end = at;
	if (gap < 0 && count < IPV6_GROUPS)
		return STATUS_INVALID_PARAMETER;
	ZeroMemory(address, sizeof *address);
	const int before = gap < 0 ? count : gap;
	CopyMemory(address, bytes, before * 2);
	CopyMemory((BYTE *)address + (IPV6_GROUPS - (count - before)) * 2, bytes + before * 2, (count - before) * 2);
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) RtlIpv6StringToAddressExW(const WCHAR *text, ipv6 *address, ULONG *scope, USHORT *port)
{
	ULONGLONG zone = 0, value = 0;
	if (!text || !address || !scope || !port)
		return STATUS_INVALID_PARAMETER;
	const BOOL bracketed = *text == '[';
	const NTSTATUS status = RtlIpv6StringToAddressW(text + bracketed, &text, address);
	if (!NT_SUCCESS(status))
		return status;
	if (*text == '%') {
		++text;
		if (!get_number(&text, TRUE, &zone))
			return STATUS_INVALID_PARAMETER;
	}
	if (bracketed) {
		if (*text++ != ']')
			return STATUS_INVALID_PARAMETER;
		if (*text == ':') {
			++text;
			if (!get_number(&text, FALSE, &value) || !value || value > 0xffff)
				return STATUS_INVALID_PARAMETER;
		}
	}
	if (*text)
		return STATUS_INVALID_PARAMETER;
	*scope = (ULONG)zone;
	*port = (USHORT)(value << 8 | value >> 8);
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) RtlIpv6StringToAddressExA(const char *text, ipv6 *address, ULONG *scope, USHORT *port)
{
	WCHAR wide[80];
	if (!text)
		return STATUS_INVALID_PARAMETER;
	widen(wide, text, ARRAYSIZE(wide));
	return RtlIpv6StringToAddressExW(wide, address, scope, port);
}

NATIVE(NTSTATUS) RtlIpv6StringToAddressA(const char *text, const char **end, ipv6 *address)
{
	WCHAR wide[80];
	const WCHAR *at = NULL;
	widen(wide, text, ARRAYSIZE(wide));
	const NTSTATUS status = RtlIpv6StringToAddressW(wide, &at, address);
	if (at)
		*end = text + (at - wide);
	return status;
}

#define ETHERNET_BYTES 6
#define ETHERNET_TEXT (ETHERNET_BYTES * 3)

NATIVE(WCHAR *) RtlEthernetAddressToStringW(const BYTE *address, WCHAR *text)
{
	static const char digits[] = "0123456789ABCDEF";
	for (int index = 0; index < ETHERNET_BYTES; ++index) {
		*text++ = digits[address[index] >> 4];
		*text++ = digits[address[index] & 15];
		*text++ = index < ETHERNET_BYTES - 1 ? '-' : 0;
	}
	return text - 1;
}

NATIVE(char *) RtlEthernetAddressToStringA(const BYTE *address, char *text)
{
	WCHAR wide[ETHERNET_TEXT];
	RtlEthernetAddressToStringW(address, wide);
	narrow(text, wide);
	return text + ETHERNET_TEXT - 1;
}

/* Six bytes of two digits each, with a hyphen or a colon between them. The reading ends after a mark that comes too early, and before any
 * other character that doesn't belong there. */
NATIVE(NTSTATUS) RtlEthernetStringToAddressW(const WCHAR *text, const WCHAR **end, BYTE *address)
{
	BYTE bytes[ETHERNET_BYTES] = {0};
	int index = 0, count = 0;
	for (;; ++text) {
		const WCHAR character = upper_character(*text);
		const int digit = character >= '0' && character <= '9' ? character - '0' : character >= 'A' && character <= 'F' ? character - 'A' + 10 : -1;
		if (digit >= 0 && count < 2) {
			bytes[index] = (BYTE)(bytes[index] << 4 | digit);
			++count;
		} else if ((*text == '-' || *text == ':') && index < ETHERNET_BYTES - 1) {
			if (count < 2) {
				++text;
				break;
			}
			++index;
			count = 0;
		} else {
			break;
		}
	}
	*end = text;
	if (index < ETHERNET_BYTES - 1 || count < 2 || *text == '-' || *text == ':')
		return STATUS_INVALID_PARAMETER;
	CopyMemory(address, bytes, sizeof bytes);
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) RtlEthernetStringToAddressA(const char *text, const char **end, BYTE *address)
{
	WCHAR wide[ETHERNET_TEXT + 2];
	const WCHAR *at;
	widen(wide, text, ARRAYSIZE(wide));
	const NTSTATUS status = RtlEthernetStringToAddressW(wide, &at, address);
	*end = text + (at - wide);
	return status;
}
