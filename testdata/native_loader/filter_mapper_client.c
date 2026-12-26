/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The older interface that filters are registered and searched with, piece by piece: what it writes to the registry, and which searches find it. */
#define INITGUID
#define COBJMACROS
#include <windows.h>
#include <cguid.h>
#include <dshow.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "filter_mapper_answers.inc"
#endif

DEFINE_GUID(filter_data, 0x97f7c4d4, 0x547b, 0x4a5f, 0x83, 0x32, 0x53, 0x64, 0x30, 0xad, 0x2e, 0x4d);
DEFINE_GUID(own_filter, 0x0b1f1c51, 0x7d9e, 0x4f0b, 0x8e, 0x55, 0x31, 0x5d, 0x02, 0x6a, 0x77, 0x01);
DEFINE_GUID(other_filter, 0x0b1f1c51, 0x7d9e, 0x4f0b, 0x8e, 0x55, 0x31, 0x5d, 0x02, 0x6a, 0x77, 0x02);
DEFINE_GUID(own_instance, 0x0b1f1c51, 0x7d9e, 0x4f0b, 0x8e, 0x55, 0x31, 0x5d, 0x02, 0x6a, 0x77, 0x03);
DEFINE_GUID(own_major, 0x0b1f1c51, 0x7d9e, 0x4f0b, 0x8e, 0x55, 0x31, 0x5d, 0x02, 0x6a, 0x77, 0x04);
DEFINE_GUID(own_minor, 0x0b1f1c51, 0x7d9e, 0x4f0b, 0x8e, 0x55, 0x31, 0x5d, 0x02, 0x6a, 0x77, 0x05);
DEFINE_GUID(other_minor, 0x0b1f1c51, 0x7d9e, 0x4f0b, 0x8e, 0x55, 0x31, 0x5d, 0x02, 0x6a, 0x77, 0x06);

static void tell_key(const WCHAR *path, int depth)
{
	HKEY key;
	const LONG status = RegOpenKeyExW(HKEY_CLASSES_ROOT, path, 0, KEY_READ, &key);
	note("  key \"%S\"", path);
	if (status) {
		note(" %d\n", (int)status);
		return;
	}
	/* By their names: the order they are kept in is the registry's matter. */
	WCHAR names[16][128];
	DWORD count = 0;
	for (DWORD length = ARRAYSIZE(names[0]); count < ARRAYSIZE(names) && !RegEnumValueW(key, count, names[count], &length, NULL, NULL, NULL, NULL);
		length = ARRAYSIZE(names[0]))
		++count;
	for (DWORD at = 0; at < count; ++at) {
		WCHAR name[128];
		BYTE bytes[256];
		DWORD size = sizeof bytes, type, first = at;
		for (DWORD other = at + 1; other < count; ++other)
			if (lstrcmpiW(names[other], names[first]) < 0)
				first = other;
		lstrcpyW(name, names[first]);
		lstrcpyW(names[first], names[at]);
		if (RegQueryValueExW(key, name, NULL, &type, bytes, &size))
			break;
		note(" %S=%d", name, (int)type);
		if (type == REG_SZ)
			note(":%S", (WCHAR *)bytes);
		else
			for (DWORD byte = 0; byte < size; ++byte)
				note("%c%02x", byte ? ' ' : ':', bytes[byte]);
	}
	note("\n");
	for (DWORD at = 0;; ++at) {
		WCHAR name[128], inner[400];
		DWORD length = ARRAYSIZE(name);
		if (RegEnumKeyExW(key, at, name, &length, NULL, NULL, NULL, NULL))
			break;
		wsprintfW(inner, L"%s\\%s", path, name);
		if (depth < 6)
			tell_key(inner, depth + 1);
	}
	RegCloseKey(key);
}

static void tell_registry(void)
{
	static const WCHAR *const places[] = {L"Filter", L"CLSID", L"CLSID\\{083863F1-70DE-11D0-BD40-00A0C911CE86}\\Instance"};
	static const GUID *const ids[] = {&own_filter, &other_filter, &own_instance};
	for (int place = 0; place < ARRAYSIZE(places); ++place)
		for (int id = 0; id < ARRAYSIZE(ids); ++id) {
			WCHAR path[200], text[40];
			StringFromGUID2(ids[id], text, ARRAYSIZE(text));
			wsprintfW(path, L"%s\\%s", places[place], text);
			tell_key(path, 0);
		}
}
