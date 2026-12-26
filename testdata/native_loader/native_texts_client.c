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
