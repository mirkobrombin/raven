/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Branches of the registry copied, renamed, saved to a file and loaded from it, and strings that name a library's. The exit code names the
 * first check that failed. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#ifndef REG_PROCESS_APPKEY
#define REG_PROCESS_APPKEY 1
#endif

static const WCHAR base[] = L"Software\\RavenBranch";
static WCHAR text[260];

static LONG read_text(HKEY key, const WCHAR *path, const WCHAR *name)
{
	DWORD size = sizeof text;
	text[0] = 0;
	return RegGetValueW(key, path, name, RRF_RT_REG_SZ, NULL, text, &size);
}

static int trees(HKEY key)
{
	HKEY copy;
	if (RegSetValueW(key, L"First", REG_SZ, L"default", 0) || read_text(key, L"First", NULL) || lstrcmpW(text, L"default"))
		return 10;
	if (RegSetKeyValueW(key, L"First\\Below", L"Name", REG_SZ, L"value", 12) || RegDeleteKeyValueW(key, L"First", L"Missing") != ERROR_FILE_NOT_FOUND)
		return 11;
	if (RegCreateKeyW(key, L"Second", &copy) || RegCopyTreeW(key, L"First", copy) || RegCloseKey(copy) || read_text(key, L"Second\\Below", L"Name") || lstrcmpW(text, L"value"))
		return 12;
	if (RegRenameKey(key, L"Second", L"First") != ERROR_ALREADY_EXISTS || RegRenameKey(key, L"Second", L"Third") || read_text(key, L"Third\\Below", L"Name") || !read_text(key, L"Second", NULL))
		return 13;
	return 0;
}

static int files(HKEY key)
{
	WCHAR path[MAX_PATH], shown[] = L"RavenLoaded";
	HKEY saved, remote;
	GetTempPathW(MAX_PATH, path);
	lstrcatW(path, L"raven-branch.hiv");
	DeleteFileW(path);
	if (RegOpenKeyW(key, L"First", &saved) || RegSaveKeyW(saved, path, NULL) || RegSaveKeyW(saved, path, NULL) != ERROR_ALREADY_EXISTS)
		return 20;
	/* What is loaded is seen under its name, and what changed there is in the file once it is unloaded. */
	if (RegLoadKeyW(HKEY_LOCAL_MACHINE, shown, path) || read_text(HKEY_LOCAL_MACHINE, L"RavenLoaded\\Below", L"Name") || lstrcmpW(text, L"value"))
		return 21;
	if (RegSetKeyValueW(HKEY_LOCAL_MACHINE, L"RavenLoaded\\Below", L"Name", REG_SZ, L"other", 12) || RegUnLoadKeyW(HKEY_LOCAL_MACHINE, shown) || !read_text(HKEY_LOCAL_MACHINE, shown, NULL))
		return 22;
	if (RegSetKeyValueW(saved, NULL, L"Extra", REG_SZ, L"gone", 10) || RegRestoreKeyW(saved, path, 0) || read_text(saved, L"Below", L"Name") || lstrcmpW(text, L"other") || !read_text(saved, NULL, L"Extra"))
		return 23;
	RegCloseKey(saved);
	if (!DeleteFileW(path) || RegLoadKeyW(HKEY_LOCAL_MACHINE, shown, path) != ERROR_FILE_NOT_FOUND)
		return 24;
	if (RegConnectRegistryW(NULL, HKEY_LOCAL_MACHINE, &remote) || RegCloseKey(remote) || RegConnectRegistryW(L"\\\\no-such-machine", HKEY_LOCAL_MACHINE, &remote) != ERROR_BAD_NETPATH)
		return 25;
	return 0;
}

/* What another run of this program leaves in its own hive without closing it. */
static int leave(const WCHAR *path)
{
	HKEY own;
	return RegLoadAppKeyW(path, &own, KEY_ALL_ACCESS, 0, 0) || RegSetKeyValueW(own, L"Left", L"Name", REG_SZ, L"left", 10) ? 1 : 0;
}

/* A hive of the program's own, which starts without a file and is seen only through its key. */
static int own_hive(void)
{
	static WCHAR path[MAX_PATH], command[2 * MAX_PATH + 16];
	HKEY own, again, below;
	STARTUPINFOW startup = {sizeof startup};
	PROCESS_INFORMATION child;
	DWORD code = 1;
	GetTempPathW(MAX_PATH, path);
	lstrcatW(path, L"raven-own.hiv");
	DeleteFileW(path);
	if (RegLoadAppKeyW(path, &own, KEY_ALL_ACCESS, 0, 1) != ERROR_INVALID_PARAMETER || RegLoadAppKeyW(path, &own, KEY_ALL_ACCESS, 0, 0))
		return 40;
	if (RegSetKeyValueW(own, L"First\\Below", L"Name", REG_SZ, L"value", 12) || RegLoadAppKeyW(path, &again, KEY_READ, 0, 0) ||
		read_text(again, L"First\\Below", L"Name") || lstrcmpW(text, L"value"))
		return 41;
	/* A key below the first keeps the hive open. */
	if (RegCreateKeyW(own, L"First", &below) || RegCloseKey(own) || RegCloseKey(again) || read_text(below, L"Below", L"Name") || RegCloseKey(below))
		return 42;
	if (RegLoadAppKeyW(path, &own, KEY_ALL_ACCESS, REG_PROCESS_APPKEY, 0) || read_text(own, L"First\\Below", L"Name") || lstrcmpW(text, L"value") ||
		RegDeleteTreeW(own, L"First") || RegCloseKey(own))
		return 43;
	command[0] = L'"';
	GetModuleFileNameW(NULL, command + 1, MAX_PATH);
	lstrcatW(command, L"\" leave");
	if (!CreateProcessW(NULL, command, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &child) || WaitForSingleObject(child.hProcess, 20000) ||
		!GetExitCodeProcess(child.hProcess, &code) || code)
		return 44;
	CloseHandle(child.hThread);
	CloseHandle(child.hProcess);
	if (RegLoadAppKeyW(path, &own, KEY_ALL_ACCESS, 0, 0) || !read_text(own, L"First\\Below", L"Name") || read_text(own, L"Left", L"Name") ||
		lstrcmpW(text, L"left") || RegCloseKey(own))
		return 45;
	return DeleteFileW(path) ? 0 : 46;
}

static int strings(HKEY key)
{
	static WCHAR name[MAX_PATH + 8] = L"@";
	DWORD needed = 0;
	GetModuleFileNameW(NULL, name + 1, MAX_PATH);
	lstrcatW(name, L",-9");
	if (RegSetKeyValueW(key, NULL, L"Plain", REG_SZ, L"plain", 12) || RegLoadMUIStringW(key, L"Plain", text, sizeof text, &needed, 0, NULL) || needed != 12 || lstrcmpW(text, L"plain"))
		return 30;
	if (RegLoadMUIStringW(key, L"Plain", text, 6, &needed, 0, NULL) != ERROR_MORE_DATA || RegLoadMUIStringW(key, L"Plain", text, 6, NULL, REG_MUI_STRING_TRUNCATE, NULL) || lstrcmpW(text, L"pl"))
		return 31;
	/* This program has no string table. */
	if (RegSetKeyValueW(key, NULL, L"Named", REG_SZ, name, (lstrlenW(name) + 1) * 2) || RegLoadMUIStringW(key, L"Named", text, sizeof text, NULL, 0, NULL) != ERROR_RESOURCE_TYPE_NOT_FOUND)
		return 32;
	return 0;
}

int raven_entry(void)
{
	HKEY key;
	int failed;
	const WCHAR *line = GetCommandLineW();
	const int length = lstrlenW(line);
	if (length > 6 && !lstrcmpW(line + length - 6, L" leave")) {
		GetTempPathW(MAX_PATH, text);
		lstrcatW(text, L"raven-own.hiv");
		ExitProcess(leave(text));
	}
	RegDeleteTreeW(HKEY_CURRENT_USER, base);
	if (RegCreateKeyW(HKEY_CURRENT_USER, base, &key))
		return 1;
	if ((failed = trees(key)) || (failed = files(key)) || (failed = strings(key)) || (failed = own_hive()))
		return failed;
	RegCloseKey(key);
	return RegDeleteTreeW(HKEY_CURRENT_USER, base) ? 2 : 0;
}
