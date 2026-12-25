/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The configuration manager beside the tree of devices: classes and their keys, the profile of the hardware, resources, ranges and
 * what the root of the tree answers to requests of a change. */
#include <windows.h>
#include "measured_lines.h"
#include "device_settings_answers.inc"

typedef UINT_PTR word;
static HMODULE library;
static WCHAR text[2048];
static char narrow[2048];
static const GUID display = {0x4d36e968, 0xe325, 0x11ce, {0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18}};
static const GUID nothing = {0x12345678, 0x1234, 0x1234, {1, 2, 3, 4, 5, 6, 7, 8}};
static const GUID disk_interface = {0x53f56307, 0xb6bf, 0x11d0, {0x94, 0xf2, 0x00, 0xa0, 0xc9, 0x1e, 0xfb, 0x8b}};
/* DEVPKEY_DeviceClass_Name, _ClassName and _Icon, and DEVPKEY_NAME. */
typedef struct { GUID group; DWORD number; } property_key;
int raven_entry(void);
static const property_key class_name = {{0x259abffc, 0x50a7, 0x47ce, {0xaf, 0x08, 0x68, 0xc9, 0xa7, 0xd7, 0x33, 0x66}}, 3};
static const property_key class_label = {{0x259abffc, 0x50a7, 0x47ce, {0xaf, 0x08, 0x68, 0xc9, 0xa7, 0xd7, 0x33, 0x66}}, 2};
static const property_key shown_name = {{0xb725f130, 0x47ef, 0x101a, {0xa5, 0xf1, 0x02, 0x60, 0x8c, 0x9e, 0xeb, 0xac}}, 10};

/* Calls by name, as the library of the compiler lacks some; ~0 when Windows has no such function. */
#define FIND(types) UINT(WINAPI *const function) types = (void *)GetProcAddress(library, name); if (!function) return ~0u
static UINT call0(const char *name) { FIND((void)); return function(); }
static UINT call1(const char *name, word a) { FIND((word)); return function(a); }
static UINT call2(const char *name, word a, word b) { FIND((word, word)); return function(a, b); }
static UINT call3(const char *name, word a, word b, word c) { FIND((word, word, word)); return function(a, b, c); }
static UINT call4(const char *name, word a, word b, word c, word d) { FIND((word, word, word, word)); return function(a, b, c, d); }
static UINT call5(const char *name, word a, word b, word c, word d, word e) { FIND((word, word, word, word, word)); return function(a, b, c, d, e); }
static UINT call6(const char *name, word a, word b, word c, word d, word e, word f)
{
	FIND((word, word, word, word, word, word));
	return function(a, b, c, d, e, f);
}
static UINT call7(const char *name, word a, word b, word c, word d, word e, word f, word g)
{
	FIND((word, word, word, word, word, word, word));
	return function(a, b, c, d, e, f, g);
}
static UINT call8(const char *name, word a, word b, word c, word d, word e, word f, word g, word h)
{
	FIND((word, word, word, word, word, word, word, word));
	return function(a, b, c, d, e, f, g, h);
}
/* Ranges are given as 64 bits, which are two words on 32. */
#ifdef _WIN64
#define WIDE word
#else
#define WIDE ULONGLONG
#endif

static void versions(void)
{
	HANDLE machine = (HANDLE)1;
	note("version %x %x\n", call0("CM_Get_Version"), call1("CM_Get_Version_Ex", 0));
	note("available %x %x %x %x\n", call1("CM_Is_Version_Available", 0x400), call1("CM_Is_Version_Available", 0x500), call1("CM_Is_Version_Available", 0x600),
		call2("CM_Is_Version_Available_Ex", 0x400, 0));
	note("machine %x", call2("CM_Connect_MachineW", 0, (word)&machine));
	note(" %d", machine != (HANDLE)1);
	note(" none %x", call2("CM_Connect_MachineW", 0, 0));
	note(" leave %x", call1("CM_Disconnect_Machine", (word)machine));
	note(" nothing %x\n", call1("CM_Disconnect_Machine", 0));
	note("name %x", call2("CM_Connect_MachineW", (word)L"nobody", (word)&machine));
	note(" narrow %x\n", call2("CM_Connect_MachineA", (word)"nobody", (word)&machine));
	for (UINT code = 0; code < 0x40; ++code)
		note("error %x is %d\n", code, call2("CM_MapCrToWin32Err", code, 1234));
	for (UINT code = 0; code < 0x40; ++code)
		note("setup error %x is %x\n", code, call2("CM_MapCrToSpErr", code, 1234));
}
