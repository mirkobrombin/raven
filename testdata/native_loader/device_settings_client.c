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

static void states(void)
{
	DWORD value = 77, second = 78;
	BYTE profile[4 + 4 + 160 + 8];
	note("state %x", call2("CM_Get_Global_State", (word)&value, 0));
	note(" %x", value);
	note(" none %x flag %x", call2("CM_Get_Global_State", 0, 0), call2("CM_Get_Global_State", (word)&value, 1));
	value = 77;
	note(" more %x", call3("CM_Get_Global_State_Ex", (word)&value, 0, 0));
	note(" %x\n", value);
	value = 77;
	note("dock %x", call1("CM_Is_Dock_Station_Present", (word)&value));
	note(" %d none %x\n", value, call1("CM_Is_Dock_Station_Present", 0));
	note("eject %x\n", call0("CM_Request_Eject_PC"));
	for (UINT index = 0; index < 3; ++index) {
		memset(profile, 0x55, sizeof profile);
		note("profile %d %x", index, call3("CM_Get_Hardware_Profile_InfoW", index, (word)profile, 0));
		note(" %x [%S] %x\n", *(DWORD *)profile, *(DWORD *)profile == 0x55555555 ? L"" : (WCHAR *)(profile + 4), *(DWORD *)(profile + 164));
	}
	memset(profile, 0x55, sizeof profile);
	note("profile now %x", call3("CM_Get_Hardware_Profile_InfoA", 0xffffffff, (word)profile, 0));
	note(" %x [%s] %x\n", *(DWORD *)profile, *(DWORD *)profile == 0x55555555 ? "" : (char *)(profile + 4), *(DWORD *)(profile + 84));
	note("profile none %x flag %x\n", call3("CM_Get_Hardware_Profile_InfoW", 0, 0, 0), call3("CM_Get_Hardware_Profile_InfoW", 0, (word)profile, 1));
	note("flags %x", call4("CM_Get_HW_Prof_FlagsW", (word)L"HTREE\\ROOT\\0", 0, (word)&second, 0));
	note(" %x", second);
	note(" nobody %x", call4("CM_Get_HW_Prof_FlagsW", (word)L"PCI\\NOTHING\\0", 0, (word)&second, 0));
	note(" bad %x none %x", call4("CM_Get_HW_Prof_FlagsW", (word)L"nothing", 0, (word)&second, 0), call4("CM_Get_HW_Prof_FlagsW", 0, 0, (word)&second, 0));
	note(" value %x\n", call4("CM_Get_HW_Prof_FlagsW", (word)L"HTREE\\ROOT\\0", 0, 0, 0));
	note("set flags %x\n", call4("CM_Set_HW_Prof_FlagsW", (word)L"PCI\\NOTHING\\0", 0, 0, 0));
}

static BOOL prefix(const WCHAR *whole, const WCHAR *start)
{
	while (*start)
		if (*whole++ != *start++)
			return FALSE;
	return TRUE;
}

static void classes(void)
{
	GUID found;
	UINT count = 0, displays = 0, status, pci = 0, htree = 0, swd = 0;
	ULONG size;
	HKEY key;
	while ((status = call3("CM_Enumerate_Classes", count, (word)&found, 0)) == 0) {
		displays += !memcmp(&found, &display, sizeof found);
		++count;
	}
	note("classes %d display %d end %x\n", count > 10, displays, status);
	note("none %x flag %x", call3("CM_Enumerate_Classes", 0, 0, 0), call3("CM_Enumerate_Classes", 0, (word)&found, 0x1000));
	note(" interface %x\n", call3("CM_Enumerate_Classes", 0, (word)&found, 1));
	for (count = 0;; ++count) {
		size = 2048;
		if ((status = call4("CM_Enumerate_EnumeratorsW", count, (word)text, (word)&size, 0)))
			break;
		pci += !lstrcmpW(text, L"PCI");
		htree += !lstrcmpW(text, L"HTREE");
		swd += !lstrcmpW(text, L"SWD");
		if (size != (ULONG)lstrlenW(text) + 1)
			note("size %d of [%S]\n", size, text);
	}
	note("enumerators %d PCI %d HTREE %d SWD %d end %x", count > 1, pci, htree, swd, status);
	size = 2;
	note(" small %x", call4("CM_Enumerate_EnumeratorsW", 0, (word)text, (word)&size, 0));
	note(" %d", size > 2);
	note(" none %x %x\n", call4("CM_Enumerate_EnumeratorsW", 0, 0, (word)&size, 0), call4("CM_Enumerate_EnumeratorsW", 0, (word)text, 0, 0));

	size = 2048;
	note("class name %x", call4("CM_Get_Class_NameW", (word)&display, (word)text, (word)&size, 0));
	note(" [%S] %d", text, size);
	size = 3;
	note(" small %x", call4("CM_Get_Class_NameW", (word)&display, (word)text, (word)&size, 0));
	note(" %d", size);
	size = 2048;
	note(" nobody %x", call4("CM_Get_Class_NameW", (word)&nothing, (word)text, (word)&size, 0));
	note(" %d", size);
	size = 2048;
	note(" narrow %x", call4("CM_Get_Class_NameA", (word)&display, (word)narrow, (word)&size, 0));
	note(" [%s] %d", narrow, size);
	note(" none %x %x\n", call4("CM_Get_Class_NameW", 0, (word)text, (word)&size, 0), call4("CM_Get_Class_NameW", (word)&display, (word)text, 0, 0));
	size = 2048;
	note("key name %x", call4("CM_Get_Class_Key_NameW", (word)&display, (word)text, (word)&size, 0));
	note(" [%S] %d", text, size);
	size = 5;
	note(" small %x", call4("CM_Get_Class_Key_NameW", (word)&display, (word)text, (word)&size, 0));
	note(" %d", size);
	size = 2048;
	note(" nobody %x", call4("CM_Get_Class_Key_NameW", (word)&nothing, (word)text, (word)&size, 0));
	size = 2048;
	note(" narrow %x", call4("CM_Get_Class_Key_NameA", (word)&display, (word)narrow, (word)&size, 0));
	note(" [%s]\n", narrow);

	key = NULL;
	note("key %x", call6("CM_Open_Class_KeyW", (word)&display, 0, KEY_READ, 1, (word)&key, 0));
	DWORD type = 0, bytes = sizeof text;
	note(" %d", key != NULL);
	note(" %d", RegQueryValueExW(key, L"Class", NULL, &type, (BYTE *)text, &bytes));
	note(" %d [%S]\n", type, text);
	RegCloseKey(key);
	key = NULL;
	note("key by name %x", call6("CM_Open_Class_KeyW", (word)&display, (word)L"Display", KEY_READ, 1, (word)&key, 0));
	RegCloseKey(key);
	key = NULL;
	note(" all %x", call6("CM_Open_Class_KeyW", 0, 0, KEY_READ, 1, (word)&key, 0));
	RegCloseKey(key);
	note(" nobody %x", call6("CM_Open_Class_KeyW", (word)&nothing, 0, KEY_READ, 1, (word)&key, 0));
	note(" none %x", call6("CM_Open_Class_KeyW", (word)&display, 0, KEY_READ, 1, 0, 0));
	key = NULL;
	note(" interface %x", call6("CM_Open_Class_KeyW", (word)&disk_interface, 0, KEY_READ, 1, (word)&key, 1));
	note(" %d how %x\n", key != NULL, call6("CM_Open_Class_KeyW", (word)&display, 0, KEY_READ, 9, (word)&key, 0));
	RegCloseKey(key);
	note("delete nobody %x", call2("CM_Delete_Class_Key", (word)&nothing, 0));
	note(" none %x\n", call2("CM_Delete_Class_Key", 0, 0));
}

static void properties(void)
{
	property_key keys[64];
	ULONG size = sizeof text, type = 0, count = 0;
	note("property %x", call6("CM_Get_Class_PropertyW", (word)&display, (word)&class_name, (word)&type, (word)text, (word)&size, 0));
	note(" %x [%S] %d", type, text, size);
	size = sizeof text;
	note(" label %x", call6("CM_Get_Class_PropertyW", (word)&display, (word)&class_label, (word)&type, (word)text, (word)&size, 0));
	note(" %x", type);
	size = sizeof text;
	note(" name %x", call6("CM_Get_Class_PropertyW", (word)&display, (word)&shown_name, (word)&type, (word)text, (word)&size, 0));
	note(" %x", type);
	size = 2;
	note(" small %x", call6("CM_Get_Class_PropertyW", (word)&display, (word)&class_name, (word)&type, (word)text, (word)&size, 0));
	note(" %d", size);
	size = sizeof text;
	note(" nobody %x", call6("CM_Get_Class_PropertyW", (word)&nothing, (word)&class_name, (word)&type, (word)text, (word)&size, 0));
	property_key odd = {nothing, 5};
	size = sizeof text;
	note(" odd %x", call6("CM_Get_Class_PropertyW", (word)&display, (word)&odd, (word)&type, (word)text, (word)&size, 0));
	note(" %x %d\n", type, size);
	note("properties %x", call4("CM_Get_Class_Property_Keys", (word)&display, 0, (word)&count, 0));
	note(" %d", count > 2);
	count = 64;
	note(" all %x", call4("CM_Get_Class_Property_Keys", (word)&display, (word)keys, (word)&count, 0));
	UINT found = 0;
	for (UINT index = 0; index < count; ++index)
		found += !memcmp(keys + index, &class_name, sizeof class_name);
	note(" %d", found);
	count = 0;
	note(" nobody %x", call4("CM_Get_Class_Property_Keys", (word)&nothing, 0, (word)&count, 0));
	note(" %d\n", count);
	/* What the registry holds of a class: who may use its devices, and how. */
	for (UINT index = 0x18; index < 0x1d; ++index) {
		size = sizeof text;
		type = 99;
		note("class value %x %x", index, call7("CM_Get_Class_Registry_PropertyW", (word)&display, index, (word)&type, (word)text, (word)&size, 0, 0));
		note(" %x\n", type);
	}
	size = 0;
	note("interface keys %x", call4("CM_Get_Device_Interface_Property_KeysW", (word)L"\\\\?\\nothing", 0, (word)&size, 0));
	note(" alias %x", call5("CM_Get_Device_Interface_AliasW", (word)L"\\\\?\\nothing", (word)&disk_interface, (word)text, (word)&size, 0));
	HKEY key;
	note(" key %x", call5("CM_Open_Device_Interface_KeyW", (word)L"\\\\?\\nothing", KEY_READ, 1, (word)&key, 0));
	note(" delete %x", call2("CM_Delete_Device_Interface_KeyW", (word)L"\\\\?\\nothing", 0));
	note(" unregister %x\n", call2("CM_Unregister_Device_InterfaceW", (word)L"\\\\?\\nothing", 0));
}
