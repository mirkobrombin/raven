/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The security of a folder set together with that of everything in it, and what the program is told on the way. */
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include "measured_lines.h"
#include "tree_security_answers.inc"

static WCHAR base[MAX_PATH];
static UINT length, turns, stop_at;

static WCHAR *below(const WCHAR *name)
{
	static WCHAR paths[4][MAX_PATH];
	static UINT turn;
	WCHAR *const path = paths[turn++ % 4];
	wsprintfW(path, L"%s%s", base, name);
	return path;
}

/* The entries of a file's list: kind, flags, rights and who. */
static void show(const WCHAR *name)
{
	PSECURITY_DESCRIPTOR found = NULL;
	ACL *list = NULL;
	SECURITY_DESCRIPTOR_CONTROL control = 0;
	DWORD revision;
	const DWORD status = GetNamedSecurityInfoW(below(name), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, &list, NULL, &found);
	note("[%S] %d", name, status);
	if (!status) {
		GetSecurityDescriptorControl(found, &control, &revision);
		note(" protected %d", (control & SE_DACL_PROTECTED) != 0);
		UINT explicit_count = 0, inherited = 0;
		for (UINT index = 0; list && index < list->AceCount; ++index) {
			ACE_HEADER *entry;
			if (!GetAce(list, index, (void **)&entry))
				continue;
			if (entry->AceFlags & INHERITED_ACE)
				++inherited;
			else
				++explicit_count, note(" %d:%x:%x", entry->AceType, entry->AceFlags, ((ACCESS_ALLOWED_ACE *)entry)->Mask);
		}
		note(" own %d from the folder %d", explicit_count, inherited > 0);
		LocalFree(found);
	}
	note("\n");
}

static void set(const WCHAR *name, const WCHAR *text)
{
	PSECURITY_DESCRIPTOR made = NULL;
	ACL *list = NULL;
	BOOL there, preset;
	ConvertStringSecurityDescriptorToSecurityDescriptorW(text, SDDL_REVISION_1, &made, NULL);
	GetSecurityDescriptorDacl(made, &there, &list, &preset);
	note("set [%S] %d\n", name, SetNamedSecurityInfoW(below(name), SE_FILE_OBJECT,
		DACL_SECURITY_INFORMATION | (text[2] == 'P' ? PROTECTED_DACL_SECURITY_INFORMATION : 0), NULL, NULL, list, NULL));
	LocalFree(made);
}

static void WINAPI told(WCHAR *name, DWORD status, PROG_INVOKE_SETTING *when, void *context, BOOL done)
{
	note("told [%S] %d when %d context %d done %d\n", (UINT)lstrlenW(name) >= length ? name + length : name, status, *when, (int)(INT_PTR)context, done);
	if (++turns == stop_at)
		*when = ProgressCancelOperation;
}

static void make(void)
{
	HANDLE file;
	CreateDirectoryW(below(L""), NULL);
	CreateDirectoryW(below(L"\\one"), NULL);
	CreateDirectoryW(below(L"\\one\\deep"), NULL);
	CreateDirectoryW(below(L"\\two"), NULL);
	static const WCHAR *const files[] = {L"\\one\\deep\\last.txt", L"\\one\\a.txt", L"\\b.txt", L"\\two\\c.txt"};
	for (UINT index = 0; index < ARRAYSIZE(files); ++index)
		if ((file = CreateFileW(below(files[index]), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL)) != INVALID_HANDLE_VALUE)
			CloseHandle(file);
}

static void all(void)
{
	static const WCHAR *const names[] = {L"", L"\\b.txt", L"\\one", L"\\one\\a.txt", L"\\one\\deep", L"\\one\\deep\\last.txt", L"\\two", L"\\two\\c.txt"};
	for (UINT index = 0; index < ARRAYSIZE(names); ++index)
		show(names[index]);
}

int raven_entry(void)
{
	PSECURITY_DESCRIPTOR made = NULL;
	ACL *list = NULL;
	BOOL there, preset;
	/* The headers leave this one out. */
	DWORD(WINAPI *const tree_set)(LPWSTR, SE_OBJECT_TYPE, SECURITY_INFORMATION, PSID, PSID, PACL, PACL, DWORD, void *, PROG_INVOKE_SETTING, void *) =
		(void *)GetProcAddress(LoadLibraryW(L"advapi32.dll"), "TreeSetNamedSecurityInfoW");
	DWORD(WINAPI *const tree_reset)(LPWSTR, SE_OBJECT_TYPE, SECURITY_INFORMATION, PSID, PSID, PACL, PACL, BOOL, void *, PROG_INVOKE_SETTING, void *) =
		(void *)GetProcAddress(LoadLibraryW(L"advapi32.dll"), "TreeResetNamedSecurityInfoW");
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	GetTempPathW(MAX_PATH, base);
	lstrcatW(base, L"raven tree security");
	length = lstrlenW(base);
	make();
	/* Whole access stays with everyone, so that the test may always go on. */
	ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;OICI;FA;;;WD)", SDDL_REVISION_1, &made, NULL);
	GetSecurityDescriptorDacl(made, &there, &list, &preset);
	set(L"\\one\\a.txt", L"D:P(A;;FA;;;WD)");
	set(L"\\one\\deep", L"D:(A;OICI;FA;;;WD)(A;;FR;;;BU)");
	all();
	note("set the tree %d\n", tree_set(below(L""), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, list, NULL, TREE_SEC_INFO_SET, told, ProgressInvokeEveryObject, (void *)5));
	all();
	note("reset but keep %d\n", tree_reset(below(L""), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, list, NULL, TRUE, told, ProgressInvokeEveryObject, (void *)6));
	all();
	turns = 0, stop_at = 3;
	note("reset and stop %d\n", tree_reset(below(L""), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, list, NULL, FALSE, told, ProgressInvokeEveryObject, NULL));
	stop_at = 0;
	note("reset %d\n", tree_reset(below(L""), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, list, NULL, FALSE, told, ProgressInvokePrePostError, NULL));
	all();
	set(L"\\one\\a.txt", L"D:P(A;;FA;;;WD)");
	note("reset by action %d\n", tree_set(below(L""), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, list, NULL, 2, told, ProgressInvokeOnError, NULL));
	show(L"\\one\\a.txt");
	note("quiet %d", tree_reset(below(L""), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, list, NULL, FALSE, NULL, ProgressInvokeNever, NULL));
	note(" nowhere %d", tree_reset(below(L"\\nowhere"), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, list, NULL, FALSE, NULL, ProgressInvokeNever, NULL));
	note(" no name %d", tree_reset(NULL, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, list, NULL, FALSE, NULL, ProgressInvokeNever, NULL));
	note(" action %d\n", tree_set(below(L""), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, list, NULL, 9, NULL, ProgressInvokeNever, NULL));
	note("nowhere told %d\n", tree_reset(below(L"\\nowhere"), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, list, NULL, FALSE, told, ProgressInvokeEveryObject, NULL));
	LocalFree(made);
	static const WCHAR *const files[] = {L"\\one\\deep\\last.txt", L"\\one\\a.txt", L"\\b.txt", L"\\two\\c.txt"}, *const folders[] = {L"\\one\\deep", L"\\one", L"\\two", L""};
	for (UINT index = 0; index < ARRAYSIZE(files); ++index)
		DeleteFileW(below(files[index]));
	for (UINT index = 0; index < ARRAYSIZE(folders); ++index)
		RemoveDirectoryW(below(folders[index]));
	measured_end();
	return 0;
}
