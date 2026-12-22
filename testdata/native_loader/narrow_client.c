/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Functions with narrow text that stand on their wide form: names, buffers that say whether they were filled, and counted buffers. */
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0a00
#include <windows.h>

static BOOL same(const char *left, const char *right)
{
	return !lstrcmpA(left, right);
}

static int files(void)
{
	char folder[MAX_PATH], from[MAX_PATH], link[MAX_PATH + 8], volume[MAX_PATH];
	if (!GetTempPathA(MAX_PATH, folder) || !GetTempFileNameA(folder, "na", 0, from))
		return 20;
	lstrcpyA(link, from);
	lstrcatA(link, ".link");
	if (!CreateHardLinkA(link, from, NULL) || GetFileAttributesA(link) == INVALID_FILE_ATTRIBUTES)
		return 21;
	DeleteFileA(link);
	DeleteFileA(from);
	if (!GetVolumePathNameA("C:\\windows\\system32", volume, MAX_PATH) || !same(volume, "C:\\"))
		return 22;
	const HANDLE mutex = CreateMutexExA(NULL, "narrow name", 0, MUTEX_ALL_ACCESS), again = OpenMutexW(SYNCHRONIZE, FALSE, L"narrow name");
	return mutex && again ? 0 : 23;
}

static int menus(void)
{
	char text[16];
	const HMENU menu = CreatePopupMenu();
	if (!InsertMenuA(menu, 0, MF_BYPOSITION | MF_STRING, 5, "Caf\xe9") || !InsertMenuA(menu, 1, MF_BYPOSITION | MF_SEPARATOR, 0, NULL))
		return 30;
	if (GetMenuStringA(menu, 0, text, sizeof text, MF_BYPOSITION) != 4 || !same(text, "Caf\xe9"))
		return 31;
	if (!ModifyMenuA(menu, 5, MF_BYCOMMAND | MF_STRING, 6, "Other") || GetMenuStringA(menu, 6, text, sizeof text, MF_BYCOMMAND) != 5)
		return 32;
	return DestroyMenu(menu) ? 0 : 33;
}

static int accelerators(void)
{
	static ACCEL key = {FVIRTKEY, VK_F5, 7};
	static MSG message;
	const HWND window = CreateWindowExA(0, "STATIC", "narrow window", 0, 0, 0, 1, 1, NULL, NULL, NULL, NULL);
	const HACCEL table = CreateAcceleratorTableA(&key, 1);
	if (!window || FindWindowExA(NULL, NULL, "STATIC", "narrow window") != window)
		return 35;
	message.hwnd = window;
	message.message = WM_KEYDOWN;
	message.wParam = VK_F5;
	if (!table || !TranslateAcceleratorA(window, table, &message))
		return 36;
	message.wParam = VK_F6;
	if (TranslateAcceleratorA(window, table, &message) || LoadAcceleratorsA(NULL, "no such table"))
		return 37;
	return DestroyAcceleratorTable(table) && DestroyWindow(window) ? 0 : 38;
}

static int security(void)
{
	char name[64];
	DWORD length = sizeof name;
	LUID luid;
	if (!LookupPrivilegeValueA(NULL, "SeDebugPrivilege", &luid) || !LookupPrivilegeNameA(NULL, &luid, name, &length))
		return 40;
	return same(name, "SeDebugPrivilege") && length == 16 ? 0 : 41;
}

int raven_entry(void)
{
	int failed = files();
	if (!failed)
		failed = menus();
	if (!failed)
		failed = accelerators();
	return failed ? failed : security();
}
