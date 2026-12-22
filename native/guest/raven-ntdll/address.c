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
