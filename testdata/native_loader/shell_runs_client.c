/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The counts of unread mail the shell keeps, folders bound to by lists, and what data objects of files say. */
#define COBJMACROS
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <shlwapi.h>
#include "measured_lines.h"
#include "shell_runs_answers.inc"

#define ADDRESS L"raven-test@example.org"

static void mail(void)
{
	DWORD count = 77;
	FILETIME time = {0}, later = {0xffffffff, 0x7fffffff};
	WCHAR program[64] = L"", name[64];
	BOOL listed = FALSE;
	note("mail set %x", SHSetUnreadMailCountW(ADDRESS, 5, L"mail.exe /inbox"));
	note(" %x", SHGetUnreadMailCountW(NULL, ADDRESS, &count, &time, program, ARRAYSIZE(program)));
	note(" %d %d [%S]\n", count, time.dwHighDateTime != 0, program);
	note("mail small %x", SHGetUnreadMailCountW(NULL, ADDRESS, NULL, NULL, program, 3));
	note(" other %x", SHGetUnreadMailCountW(NULL, L"raven-nobody@example.org", &count, NULL, NULL, 0));
	note(" all %x", SHGetUnreadMailCountW(NULL, NULL, &count, NULL, NULL, 0));
	note(" %d", count);
	note(" later %x", SHGetUnreadMailCountW(NULL, NULL, &count, &later, NULL, 0));
	note(" %d", count);
	note(" program of all %x\n", SHGetUnreadMailCountW(NULL, NULL, &count, NULL, program, ARRAYSIZE(program)));
	note("mail none %x", SHSetUnreadMailCountW(NULL, 1, L"a"));
	note(" %x\n", SHSetUnreadMailCountW(ADDRESS, 1, NULL));
	HRESULT result;
	DWORD index = 0;
	for (; SUCCEEDED(result = SHEnumerateUnreadMailAccountsW(NULL, index, name, ARRAYSIZE(name))) && index < 50; ++index)
		listed |= !lstrcmpW(name, ADDRESS);
	note("accounts listed %d end %x\n", listed, result);
	SHDeleteKeyW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\UnreadMail\\" ADDRESS);
}

static void lists(void)
{
	WCHAR windows[MAX_PATH], text[MAX_PATH] = L"";
	PIDLIST_ABSOLUTE list = NULL;
	IShellFolder *folder = NULL, *desktop = NULL;
	PCUITEMID_CHILD last = NULL;
	STRRET name;
	GetWindowsDirectoryW(windows, MAX_PATH);
	lstrcatW(windows, L"\\system32");
	note("list %x", SHParseDisplayName(windows, NULL, &list, 0, NULL));
	SHGetDesktopFolder(&desktop);
	note(" bind %x", SHBindToFolderIDListParent(NULL, (PCUIDLIST_RELATIVE)list, &IID_IShellFolder, (void **)&folder, &last));
	if (folder) {
		note(" %x", IShellFolder_GetDisplayNameOf(folder, last, SHGDN_INFOLDER | SHGDN_FORPARSING, &name));
		StrRetToBufW(&name, last, text, MAX_PATH);
		note(" [%d]", !lstrcmpiW(text, L"system32"));
		PITEMID_CHILD real = NULL;
		note(" real %x", SHGetRealIDL(folder, last, &real));
		note(" %d", real != NULL);
		CoTaskMemFree(real);
		IDataObject *data = NULL;
		DWORD attributes = 77;
		UINT count = 77;
		const PIDLIST_ABSOLUTE parent = (PIDLIST_ABSOLUTE)ILClone((PCUIDLIST_RELATIVE)list);
		ILRemoveLastID((PUIDLIST_RELATIVE)parent);
		note(" data %x\n", CIDLData_CreateFromIDArray(parent, 1, (PCUIDLIST_RELATIVE_ARRAY)&last, &data));
		if (data) {
			note("attributes %x", SHGetAttributesFromDataObject(data, SFGAO_FOLDER | SFGAO_FILESYSTEM, &attributes, &count));
			note(" %x %u", attributes, count);
			note(" none %x", SHGetAttributesFromDataObject(data, SFGAO_LINK, &attributes, NULL));
			note(" %x", attributes);
			IDataObject_Release(data);
		}
		attributes = count = 77;
		note(" nothing %x", SHGetAttributesFromDataObject(NULL, SFGAO_FOLDER, &attributes, &count));
		note(" %x %u\n", attributes, count);
		CoTaskMemFree(parent);
		IShellFolder_Release(folder);
	}
	folder = NULL;
	note("from the desktop %x", SHBindToFolderIDListParentEx(desktop, (PCUIDLIST_RELATIVE)list, NULL, &IID_IShellFolder, (void **)&folder, NULL));
	note(" %d", folder != NULL);
	if (folder)
		IShellFolder_Release(folder);
	note("\n");
	IShellFolder_Release(desktop);
	CoTaskMemFree(list);
}

static void rest(void)
{
	DWORD status = 77;
	note("offline %x", SHIsFileAvailableOffline(L"C:\\windows", &status));
	note(" load %x", SHLoadInProc(&CLSID_ShellLink));
	note(" users %d", SHTestTokenMembership(NULL, DOMAIN_ALIAS_RID_USERS));
	note(" guests %d\n", SHTestTokenMembership(NULL, DOMAIN_ALIAS_RID_GUESTS));
}

int raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	CoInitialize(NULL);
	mail();
	lists();
	rest();
	CoUninitialize();
	measured_end();
	return 0;
}
