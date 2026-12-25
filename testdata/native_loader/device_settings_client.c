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

static void devices(void)
{
	DWORD root = 0, other = 0, value = 0, type = 0, size = 4;
	HKEY key = NULL;
	call3("CM_Locate_DevNodeW", (word)&root, 0, 0);
	for (UINT where = 0; where < 5; ++where) {
		static const UINT kinds[] = {0, 1, 0x100, 0x200, 0x10};
		key = NULL;
		note("device key %x %x", kinds[where], call6("CM_Open_DevNode_Key", root, KEY_READ, 0, 1, (word)&key, kinds[where]));
		note(" %d", key != NULL);
		if (key)
			RegCloseKey(key);
		note(" nobody %x\n", call6("CM_Open_DevNode_Key", 0x7fffffff, KEY_READ, 0, 1, (word)&key, kinds[where]));
	}
	note("none %x", call6("CM_Open_DevNode_Key", root, KEY_READ, 0, 1, 0, 0));
	note(" delete %x %x\n", call3("CM_Delete_DevNode_Key", root, 0, 0), call3("CM_Delete_DevNode_Key", 0x7fffffff, 0, 0));
	note("custom %x", call6("CM_Get_DevNode_Custom_PropertyW", root, (word)L"Nothing", (word)&type, (word)&value, (word)&size, 0));
	note(" %d nobody %x", size, call6("CM_Get_DevNode_Custom_PropertyW", 0x7fffffff, (word)L"Nothing", (word)&type, (word)&value, (word)&size, 0));
	note(" none %x\n", call6("CM_Get_DevNode_Custom_PropertyW", root, 0, (word)&type, (word)&value, (word)&size, 0));
	note("set %x", call5("CM_Set_DevNode_Registry_PropertyW", 0x7fffffff, 1, (word)L"x", 4, 0));
	note(" property %x", call6("CM_Set_DevNode_PropertyW", 0x7fffffff, (word)&shown_name, 0x12, (word)L"x", 4, 0));
	note(" problem %x\n", call3("CM_Set_DevNode_Problem", 0x7fffffff, 1, 0));
	note("disable root %x nobody %x", call2("CM_Disable_DevNode", root, 0), call2("CM_Disable_DevNode", 0x7fffffff, 0));
	note(" enable %x %x\n", call2("CM_Enable_DevNode", root, 0), call2("CM_Enable_DevNode", 0x7fffffff, 0));
	note("setup %x again %x", call2("CM_Setup_DevNode", 0x7fffffff, 0), call2("CM_Reenumerate_DevNode", 0x7fffffff, 0));
	note(" root %x flag %x\n", call2("CM_Reenumerate_DevNode", root, 0), call2("CM_Reenumerate_DevNode", root, 0x100));
	note("uninstall %x", call2("CM_Uninstall_DevNode", 0x7fffffff, 0));
	note(" remove %x\n", call2("CM_Remove_SubTree", 0x7fffffff, 0));
	UINT veto = 77;
	text[0] = 0;
	note("take away root %x", call5("CM_Query_And_Remove_SubTreeW", root, (word)&veto, (word)text, 260, 0));
	note(" %d [%S]", veto, text);
	note(" nobody %x\n", call5("CM_Query_And_Remove_SubTreeW", 0x7fffffff, (word)&veto, (word)text, 260, 0));
	veto = 77;
	text[0] = 0;
	note("eject root %x", call5("CM_Request_Device_EjectW", root, (word)&veto, (word)text, 260, 0));
	note(" %d [%S]", veto, text);
	note(" nobody %x", call5("CM_Request_Device_EjectW", 0x7fffffff, (word)&veto, (word)text, 260, 0));
	note(" ask %x\n", call2("CM_Query_Remove_SubTree", 0x7fffffff, 0));
	note("make %x", call4("CM_Create_DevNodeW", (word)&other, (word)L"nothing", root, 0));
	note(" none %x move %x", call4("CM_Create_DevNodeW", 0, (word)L"ROOT\\NOTHING\\0000", root, 0), call3("CM_Move_DevNode", 0x7fffffff, root, 0));
	note(" name %x driver %x\n", call3("CM_Add_IDW", 0x7fffffff, (word)L"x", 0), call2("CM_Register_Device_Driver", 0x7fffffff, 0));
	note("install %x", call8("CM_Install_DevNodeW", 0x7fffffff, 0, 0, 0, 0, 0, 0, 0));
	note(" detect %x profile %x", call1("CM_Run_Detection", 0), call2("CM_Set_HW_Prof", 0, 0));
	note(" register %x\n", call6("CM_Register_Device_InterfaceW", 0x7fffffff, (word)&disk_interface, 0, (word)text, (word)&size, 0));
}

static void resources(void)
{
	DWORD root = 0, value = 77, type = 0;
	word first = 0, next = 0;
	call3("CM_Locate_DevNodeW", (word)&root, 0, 0);
	for (UINT kind = 0; kind < 7; ++kind) {
		first = 0;
		note("set %d of root %x", kind, call3("CM_Get_First_Log_Conf", (word)&first, root, kind));
		note(" %d nobody %x\n", first != 0, call3("CM_Get_First_Log_Conf", (word)&first, 0x7fffffff, kind));
	}
	note("without place %x", call3("CM_Get_First_Log_Conf", 0, root, 2));
	note(" next %x", call3("CM_Get_Next_Log_Conf", (word)&next, 0, 0));
	note(" priority %x free %x", call3("CM_Get_Log_Conf_Priority", 0, (word)&value, 0), call2("CM_Free_Log_Conf", 0, 0));
	note(" handle %x\n", call1("CM_Free_Log_Conf_Handle", 0));
	note("resource %x", call5("CM_Get_Next_Res_Des", (word)&next, 0, 0, (word)&type, 0));
	note(" size %x data %x", call3("CM_Get_Res_Des_Data_Size", (word)&value, 0, 0), call4("CM_Get_Res_Des_Data", 0, (word)text, 100, 0));
	note(" free %x handle %x\n", call3("CM_Free_Res_Des", 0, 0, 0), call1("CM_Free_Res_Des_Handle", 0));
	note("add %x nobody %x", call4("CM_Add_Empty_Log_Conf", (word)&first, root, 0x2000, 0), call4("CM_Add_Empty_Log_Conf", (word)&first, 0x7fffffff, 0x2000, 0));
	note(" resource %x", call6("CM_Add_Res_Des", (word)&next, 0, 1, (word)text, 32, 0));
	note(" other %x\n", call6("CM_Modify_Res_Des", (word)&next, 0, 1, (word)text, 32, 0));
	note("detect %x", call6("CM_Detect_Resource_Conflict", root, 1, (word)text, 32, (word)&value, 0));
	note(" list %x", call7("CM_Query_Resource_Conflict_List", (word)&next, 0x7fffffff, 1, (word)text, 32, 0, 0));
	note(" count %x details %x free %x\n", call2("CM_Get_Resource_Conflict_Count", 0, (word)&value), call3("CM_Get_Resource_Conflict_DetailsW", 0, 0, (word)text),
		call1("CM_Free_Resource_Conflict_Handle", 0));
	note("arbiter %x", call5("CM_Query_Arbitrator_Free_Data", (word)text, 100, root, 1, 0));
	note(" size %x\n", call4("CM_Query_Arbitrator_Free_Size", (word)&value, root, 1, 0));
}

static void ranges(void)
{
	word list = 0, second = 0, at = 0;
	ULONGLONG start = 0, end = 0;
	note("list %x", call2("CM_Create_Range_List", (word)&list, 0));
	note(" %d none %x flag %x", list != 0, call2("CM_Create_Range_List", 0, 0), call2("CM_Create_Range_List", (word)&second, 1));
	note(" second %x\n", call2("CM_Create_Range_List", (word)&second, 0));
	UINT(WINAPI *const add)(WIDE, WIDE, word, ULONG) = (void *)GetProcAddress(library, "CM_Add_Range");
	UINT(WINAPI *const drop)(WIDE, WIDE, word, ULONG) = (void *)GetProcAddress(library, "CM_Delete_Range");
	UINT(WINAPI *const test)(WIDE, WIDE, word, ULONG) = (void *)GetProcAddress(library, "CM_Test_Range_Available");
	UINT(WINAPI *const invert)(word, word, WIDE, ULONG) = (void *)GetProcAddress(library, "CM_Invert_Range_List");
	note("have %d %d %d %d\n", add != NULL, drop != NULL, test != NULL, invert != NULL);
	if (list && add && drop && test && invert) {
		note("add %x", add(10, 20, list, 0));
		note(" %x %x", add(30, 40, list, 0), add(15, 32, list, 1));
		note(" wrong %x list %x", add(9, 3, list, 0), add(1, 2, 0, 0));
		note(" test %x %x", test(1, 5, list, 0), test(12, 13, list, 0));
		note(" delete %x\n", drop(12, 14, list, 0));
		UINT status = call5("CM_First_Range", list, (word)&start, (word)&end, (word)&at, 0);
		for (UINT turn = 0; !status && turn < 10; ++turn) {
			note("range %d %d\n", (int)start, (int)end);
			status = call4("CM_Next_Range", (word)&at, (word)&start, (word)&end, 0);
		}
		note("end %x", status);
		note(" invert %x", invert(list, second, 100, 0));
		note(" copy %x", call3("CM_Dup_Range_List", list, second, 0));
		note(" merge %x", call4("CM_Merge_Range_List", list, second, second, 0));
		note(" cut %x\n", call4("CM_Intersect_Range_List", list, second, second, 0));
	}
	note("free %x none %x\n", call2("CM_Free_Range_List", list, 0), call2("CM_Free_Range_List", 0, 0));
	call2("CM_Free_Range_List", second, 0);
}

static void others(void)
{
	note("detection %x", call1("CMP_Init_Detection", 0));
	note(" logon %x", call2("CMP_Report_LogOn", 0, 0));
	note(" installs %x services %x\n", call1("CMP_WaitNoPendingInstallEvents", 0), call1("CMP_WaitServicesAvailable", 0));
	ULONG size = 0;
	note("blocked %x\n", call4("CMP_GetBlockedDriverInfo", 0, (word)&size, 0, 0));
	note("driver %x %x\n", call4("CM_Get_Device_Interface_List_SizeW", 0, 0, 0, 0), call3("CM_Get_Device_ID_Size", 0, 0, 0));
	/* A filter of all interfaces of a class, one for a device that is not there, and one that is wrong. */
	struct { DWORD size, flags, type, reserved; GUID guid; WCHAR rest[196]; } filter = {416, 0, 0, 0, disk_interface};
	word told = 0;
	note("tell %x", call4("CM_Register_Notification", (word)&filter, 0, (word)raven_entry, (word)&told));
	note(" %d", told != 0);
	note(" stop %x", call1("CM_Unregister_Notification", told));
	note(" none %x", call1("CM_Unregister_Notification", 0));
	told = 0;
	note(" place %x callback %x", call4("CM_Register_Notification", (word)&filter, 0, (word)raven_entry, 0), call4("CM_Register_Notification", (word)&filter, 0, 0, (word)&told));
	filter.size = 10;
	note(" size %x", call4("CM_Register_Notification", (word)&filter, 0, (word)raven_entry, (word)&told));
	filter.size = 416;
	filter.type = 7;
	note(" type %x", call4("CM_Register_Notification", (word)&filter, 0, (word)raven_entry, (word)&told));
	filter.type = 2;
	filter.rest[0] = 0;
	*(WCHAR *)&filter.guid = 0;
	note(" device %x\n", call4("CM_Register_Notification", (word)&filter, 0, (word)raven_entry, (word)&told));
}

int raven_entry(void)
{
	library = LoadLibraryW(L"cfgmgr32.dll");
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	versions();
	states();
	classes();
	properties();
	devices();
	resources();
	ranges();
	others();
	measured_end();
	return 0;
}
