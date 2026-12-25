/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the names of shell32.dll that stand for calls of the system or for another of its own, from before each had two forms. */
#include "items.h"
#include <userenv.h>

/* ---- names without a letter ---- */

/* The headers make these the names of one of the two forms. */
#undef ShellExecuteEx
#undef Shell_NotifyIcon
#undef DragQueryFile
#undef SHGetPathFromIDList
#undef DoEnvironmentSubst
#undef IsLFNDrive
#undef ILCreateFromPath

BOOL WINAPI ShellExecuteEx(SHELLEXECUTEINFOA *info)
{
	__typeof__(&ShellExecuteExA) call = raven_system_call("ShellExecuteExA");
	return call && call(info);
}

BOOL WINAPI Shell_NotifyIcon(DWORD what, NOTIFYICONDATAA *data)
{
	__typeof__(&Shell_NotifyIconA) call = raven_system_call("Shell_NotifyIconA");
	return call && call(what, data);
}

UINT WINAPI DragQueryFile(HDROP drop, UINT index, LPSTR file, UINT room)
{
	__typeof__(&DragQueryFileA) call = raven_system_call("DragQueryFileA");
	return call ? call(drop, index, file, room) : 0;
}

BOOL WINAPI SHGetPathFromIDList(PCIDLIST_ABSOLUTE list, LPSTR path)
{
	__typeof__(&SHGetPathFromIDListA) call = raven_system_call("SHGetPathFromIDListA");
	return call && call(list, path);
}

DWORD WINAPI DoEnvironmentSubst(LPSTR text, UINT room) { return DoEnvironmentSubstA(text, room); }
BOOL WINAPI IsLFNDrive(LPCSTR path) { return IsLFNDriveA(path); }
PIDLIST_ABSOLUTE WINAPI ILCreateFromPath(PCWSTR path) { return ILCreateFromPathW(path); }
BOOL WINAPI SHGetDiskFreeSpaceA(LPCSTR folder, ULARGE_INTEGER *own, ULARGE_INTEGER *all, ULARGE_INTEGER *left) { return GetDiskFreeSpaceExA(folder, own, all, left); }

/* ---- the registry ---- */

LONG WINAPI SHRegOpenKeyA(HKEY key, LPCSTR name, HKEY *out) { return RegOpenKeyA(key, name, out); }
LONG WINAPI SHRegOpenKeyW(HKEY key, LPCWSTR name, HKEY *out) { return RegOpenKeyW(key, name, out); }
LONG WINAPI SHRegCloseKey(HKEY key) { return RegCloseKey(key); }
LONG WINAPI SHRegDeleteKeyW(HKEY key, LPCWSTR name) { return RegDeleteKeyW(key, name); }
LONG WINAPI SHRegQueryValueA(HKEY key, LPCSTR name, LPSTR data, LONG *size) { return RegQueryValueA(key, name, data, size); }
LONG WINAPI SHRegQueryValueW(HKEY key, LPCWSTR name, LPWSTR data, LONG *size) { return RegQueryValueW(key, name, data, size); }
LONG WINAPI SHRegQueryValueExA(HKEY key, LPCSTR name, DWORD *reserved, DWORD *kind, BYTE *data, DWORD *size) { return RegQueryValueExA(key, name, reserved, kind, data, size); }
LONG WINAPI SHRegQueryValueExW(HKEY key, LPCWSTR name, DWORD *reserved, DWORD *kind, BYTE *data, DWORD *size) { return RegQueryValueExW(key, name, reserved, kind, data, size); }

/* ---- folders and files ---- */

DWORD WINAPI SheChangeDirA(LPSTR path) { return SetCurrentDirectoryA(path) ? ERROR_SUCCESS : GetLastError(); }
DWORD WINAPI SheChangeDirW(LPWSTR path) { return SetCurrentDirectoryW(path) ? ERROR_SUCCESS : GetLastError(); }

/* The folder a drive is at, from 1 for A; 0 is the one the program is at. */
DWORD WINAPI SheGetDirW(DWORD drive, LPWSTR path)
{
	WCHAR name[] = L"A:.";
	if (!drive)
		return GetCurrentDirectoryW(MAX_PATH, path) ? ERROR_SUCCESS : GetLastError();
	name[0] = (WCHAR)(L'A' + drive - 1);
	return GetFullPathNameW(name, MAX_PATH, path, NULL) ? ERROR_SUCCESS : GetLastError();
}

DWORD WINAPI SheGetDirA(DWORD drive, LPSTR path)
{
	WCHAR wide[MAX_PATH] = L"";
	const DWORD status = SheGetDirW(drive, wide);
	WideCharToMultiByte(CP_ACP, 0, wide, -1, path, MAX_PATH, NULL, NULL);
	return status;
}

int WINAPI IsNetDrive(int drive)
{
	WCHAR root[] = L"A:\\";
	root[0] += (WCHAR)drive;
	return GetDriveTypeW(root) == DRIVE_REMOTE;
}

BOOL WINAPI Win32DeleteFile(LPCWSTR path)
{
	if (!DeleteFileW(path))
		return FALSE;
	SHChangeNotify(SHCNE_DELETE, SHCNF_PATHW, path, NULL);
	return TRUE;
}
