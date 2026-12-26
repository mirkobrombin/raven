/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Small functions of ntdll that work on texts, addresses, bits, identifiers and lists: what each answers to good and to bad arguments. */
#include <winsock2.h>
#include <windows.h>
#include <in6addr.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "native_texts_answers.inc"
#endif

typedef struct { USHORT length, room; WCHAR *text; } wide_counted;
typedef struct { USHORT length, room; char *text; } counted;
typedef struct { ULONG size; ULONG *bits; } bit_map;

static HMODULE ntdll;

#define NATIVE(result, name, ...) \
	static result (NTAPI *name)(__VA_ARGS__); \
	if (!name && !(name = (void *)GetProcAddress(ntdll, #name))) { \
		note("%s missing\n", #name); \
		return; \
	}

static void bytes(const void *data, int count)
{
	for (int at = 0; at < count; ++at)
		note("%02x", ((const BYTE *)data)[at]);
}

static void wide(const wide_counted *text)
{
	note("%d/%d [", text->length, text->room);
	for (int at = 0; text->text && at < text->length / 2; ++at)
		note(text->text[at] < 127 && text->text[at] > 31 ? "%c" : "<%x>", text->text[at]);
	note("]");
}

static void ethernet(void)
{
	NATIVE(char *, RtlEthernetAddressToStringA, const BYTE *, char *)
	NATIVE(WCHAR *, RtlEthernetAddressToStringW, const BYTE *, WCHAR *)
	NATIVE(LONG, RtlEthernetStringToAddressA, const char *, const char **, BYTE *)
	NATIVE(LONG, RtlEthernetStringToAddressW, const WCHAR *, const WCHAR **, BYTE *)
	static const BYTE address[] = {0, 1, 0xab, 0xcd, 0xef, 0x9f};
	static const char *const texts[] = {"00-01-AB-CD-EF-9F", "00:01:ab:cd:ef:9f", "0-1-2-3-4-5", "00-01-AB-CD-EF", "00-01-AB-CD-EF-9F-11", "0001abcdef9f", "001-02-03-04-05-06", "00-01-AB-CD-EF-9G", "00-01-AB-CD-EF-9F x",
		"", " 00-01-AB-CD-EF-9F", "00-01:AB-CD-EF-9F", "0x-01-AB-CD-EF-9F", "00--AB-CD-EF-9F", "-00-01-AB-CD-EF-9F"};
	char text[32];
	WCHAR wide_text[32];
	const char *end = RtlEthernetAddressToStringA(address, text);
	note("ethernet %s %d", text, (int)(end - text));
	const WCHAR *wide_end = RtlEthernetAddressToStringW(address, wide_text);
	note(" %ls %d\n", wide_text, (int)(wide_end - wide_text));
	for (int at = 0; at < ARRAYSIZE(texts); ++at) {
		BYTE out[6];
		const char *stop = NULL;
		const WCHAR *wide_stop = NULL;
		memset(out, 0xee, sizeof out);
		LONG status = RtlEthernetStringToAddressA(texts[at], &stop, out);
		note("\"%s\" %x %d ", texts[at], (UINT)status, stop ? (int)(stop - texts[at]) : -1);
		bytes(out, 6);
		for (int unit = 0; (wide_text[unit] = (WCHAR)texts[at][unit]); ++unit)
			;
		memset(out, 0xee, sizeof out);
		status = RtlEthernetStringToAddressW(wide_text, &wide_stop, out);
		note(" %x %d ", (UINT)status, wide_stop ? (int)(wide_stop - wide_text) : -1);
		bytes(out, 6);
		note("\n");
	}
}

static void addresses(void)
{
	NATIVE(LONG, RtlIpv6StringToAddressA, const char *, const char **, IN6_ADDR *)
	NATIVE(LONG, RtlIpv6StringToAddressExA, const char *, IN6_ADDR *, ULONG *, USHORT *)
	static const char *const texts[] = {"::", "::1", "1:2:3:4:5:6:7:8", "fe80::1%12", "[::1]:80", "::ffff:1.2.3.4", "1:2:3", "::1 ", "12345::", "1::2::3", "", ":", ":::", "1:2:3:4:5:6:7:8:9", "abcd::EF", "::1.2.3", "::1.2.3.400",
		"g::", "1::", "0:0:0:0:0:0:0:0", "1:2:3:4:5:6:1.2.3.4", "::0x1"};
	for (int at = 0; at < ARRAYSIZE(texts); ++at) {
		IN6_ADDR out;
		const char *stop = NULL;
		ULONG scope = 0xeeee;
		USHORT port = 0xeeee;
		memset(&out, 0xab, sizeof out);
		LONG status = RtlIpv6StringToAddressA(texts[at], &stop, &out);
		note("\"%s\" %x %d ", texts[at], (UINT)status, stop ? (int)(stop - texts[at]) : -1);
		if (!status)
			bytes(&out, 16);
		memset(&out, 0xab, sizeof out);
		status = RtlIpv6StringToAddressExA(texts[at], &out, &scope, &port);
		note(" %x", (UINT)status);
		if (!status) {
			note(" ");
			bytes(&out, 16);
			note(" %x %x", (UINT)scope, port);
		}
		note("\n");
	}
}

static void bits(void)
{
	NATIVE(ULONG, RtlNumberOfSetBitsUlongPtr, ULONG_PTR)
	NATIVE(ULONG, RtlNumberOfSetBitsInRange, bit_map *, ULONG, ULONG)
	NATIVE(ULONG, RtlNumberOfClearBitsInRange, bit_map *, ULONG, ULONG)
	NATIVE(void, RtlCopyBitMap, bit_map *, bit_map *, ULONG)
	NATIVE(void, RtlExtractBitMap, bit_map *, bit_map *, ULONG, ULONG)
	NATIVE(void, RtlClearBit, bit_map *, ULONG)
	ULONG from[4] = {0x12345678, 0x9abcdef0, 0x0f0f0f0f, 0xffffffff}, to[4];
	bit_map source = {100, from}, target = {100, to};
	note("bits %d", (int)RtlNumberOfSetBitsUlongPtr(0));
	note(" %d", (int)RtlNumberOfSetBitsUlongPtr(~(ULONG_PTR)0));
	note(" %d", (int)RtlNumberOfSetBitsUlongPtr(0x12345678));
	note("\n");
	static const ULONG ranges[][2] = {{0, 100}, {0, 32}, {5, 60}, {31, 2}, {99, 1}, {99, 5}, {100, 1}, {0, 101}, {3, 0}};
	for (int at = 0; at < ARRAYSIZE(ranges); ++at) {
		const ULONG set = RtlNumberOfSetBitsInRange(&source, ranges[at][0], ranges[at][1]);
		note("range %d", (int)ranges[at][0]);
		note(" %d", (int)ranges[at][1]);
		note(": %d", (int)set);
		note(" %d", (int)RtlNumberOfClearBitsInRange(&source, ranges[at][0], ranges[at][1]));
		note("\n");
	}
	static const ULONG places[] = {0, 1, 31, 32, 37, 99};
	for (int at = 0; at < ARRAYSIZE(places); ++at) {
		source.size = 60;
		target.size = 128;
		memset(to, 0x55, sizeof to);
		RtlCopyBitMap(&source, &target, places[at] < 68 ? places[at] : 68);
		note("copy %d: %08x %08x %08x %08x", (int)places[at], (UINT)to[0], (UINT)to[1], (UINT)to[2], (UINT)to[3]);
		source.size = 128;
		target.size = 29;
		memset(to, 0x55, sizeof to);
		RtlExtractBitMap(&source, &target, places[at], 29);
		note(" extract %08x %08x\n", (UINT)to[0], (UINT)to[1]);
	}
	RtlClearBit(&source, 3);
	RtlClearBit(&source, 127);
	note("cleared %08x %08x\n", (UINT)from[0], (UINT)from[3]);
}
