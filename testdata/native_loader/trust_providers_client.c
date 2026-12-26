/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * How programs register the libraries that check signatures of their own kinds of files, what the registry keeps of it, and which kind a
 * file is of. */
#include <windows.h>
#include <wintrust.h>
#include <softpub.h>
#include <mssip.h>
#include <mscat.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "trust_providers_answers.inc"
#endif

static GUID own_kind = {0x5a1d2c3b, 0x1111, 0x4222, {0x83, 0x33, 0x44, 0x44, 0x55, 0x55, 0x66, 0x66}};
static GUID no_kind = {0x5a1d2c3c, 0x1111, 0x4222, {0x83, 0x33, 0x44, 0x44, 0x55, 0x55, 0x66, 0x66}};
static GUID programs = {0xc689aab8, 0x8e78, 0x11d0, {0x8c, 0x47, 0x00, 0xc0, 0x4f, 0xc2, 0x95, 0xee}};
static GUID generic = WINTRUST_ACTION_GENERIC_VERIFY_V2;

static void show_id(const GUID *id)
{
	WCHAR text[40];
	wsprintfW(text, L"%08lX-%04X-%04X", id->Data1, id->Data2, id->Data3);
	note(" %S", text);
	wsprintfW(text, L"%02X%02X", id->Data4[0], id->Data4[1]);
	note("-%S", text);
	wsprintfW(text, L"%02X%02X%02X%02X%02X%02X", id->Data4[2], id->Data4[3], id->Data4[4], id->Data4[5], id->Data4[6], id->Data4[7]);
	note("-%S", text);
}

/* The values under a key, as they are enumerated by name. */
static void show_key(const WCHAR *path, const WCHAR *const *names, int count)
{
	HKEY key;
	const LSTATUS status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_READ, &key);
	note(" key %ld", status);
	if (status)
		return;
	DWORD values = 0;
	RegQueryInfoKeyW(key, NULL, NULL, NULL, NULL, NULL, NULL, &values, NULL, NULL, NULL, NULL);
	note(" of %lu", values);
	for (int at = 0; at < count; ++at) {
		WCHAR text[200] = {0};
		DWORD size = sizeof text - 2, type = 0;
		const LSTATUS found = RegQueryValueExW(key, names[at], NULL, &type, (BYTE *)text, &size);
		note(" %ld", found);
		if (!found) {
			note(" %lu %lu", type, size);
			if (type == REG_BINARY)
				note(" %x", *(DWORD *)text);
			else
				note(" %S", text);
		}
	}
	RegCloseKey(key);
}

static void show_subject_keys(void)
{
	static const WCHAR *const calls[] = {L"CryptSIPDllGetSignedDataMsg", L"CryptSIPDllPutSignedDataMsg", L"CryptSIPDllCreateIndirectData", L"CryptSIPDllVerifyIndirectData",
		L"CryptSIPDllRemoveSignedDataMsg", L"CryptSIPDllIsMyFileType", L"CryptSIPDllIsMyFileType2", L"CryptSIPDllGetCaps", L"CryptSIPDllGetSealedDigest"};
	static const WCHAR *const names[] = {L"Dll", L"FuncName", L"MagicNumber", L"Magic"};
	for (int at = 0; at < ARRAYSIZE(calls); ++at) {
		WCHAR path[200];
		wsprintfW(path, L"Software\\Microsoft\\Cryptography\\OID\\EncodingType 0\\%s\\{5A1D2C3B-1111-4222-8333-444455556666}", calls[at]);
		note("%S:", calls[at]);
		show_key(path, names, ARRAYSIZE(names));
		note("\n");
	}
}

/* The provider is found by the kind that the subject names, whoever the calls were loaded for. */
static void show_call(const SIP_DISPATCH_INFO *calls)
{
	WCHAR path[MAX_PATH];
	SIP_SUBJECTINFO subject;
	DWORD encoding = 7, size = 0, error;
	BOOL done;
	if (!calls->pfGet)
		return;
	GetSystemDirectoryW(path, MAX_PATH);
	lstrcatW(path, L"\\kernel32.dll");
	memset(&subject, 0, sizeof subject);
	subject.cbSize = sizeof subject;
	subject.pwsFileName = path;
	subject.pgSubjectType = &no_kind;
	SetLastError(0xbeef);
	done = calls->pfGet(&subject, &encoding, 0, &size, NULL);
	error = GetLastError();
	note("read as nobody %d %lx\n", done, error);
	subject.pgSubjectType = &programs;
	SetLastError(0xbeef);
	done = calls->pfGet(&subject, &encoding, 0, &size, NULL);
	error = GetLastError();
	note("read %d %lx", done, done ? 0 : error);
	note(" %lx %d\n", encoding, size > 100);
	SetLastError(0xbeef);
	done = calls->pfGet(&subject, &encoding, 5, &size, NULL);
	error = GetLastError();
	note("read the sixth %d %lx\n", done, error);
	BYTE *const bytes = HeapAlloc(GetProcessHeap(), 0, 65536);
	size = 4;
	SetLastError(0xbeef);
	done = calls->pfGet(&subject, &encoding, 0, &size, bytes);
	error = GetLastError();
	note("read in no room %d %lx %d\n", done, error, size > 100);
	size = 65536;
	bytes[0] = 0;
	done = calls->pfGet(&subject, &encoding, 0, &size, bytes);
	note("read whole %d %x", done, bytes[0]);
	note(" %x %d\n", bytes[1], size > 100);
	HeapFree(GetProcessHeap(), 0, bytes);
}

static void show_subjects(void)
{
	SIP_ADD_NEWPROVIDER provider = {sizeof provider, &own_kind, (WCHAR *)L"kernel32.dll", NULL, (WCHAR *)L"IsMine", (WCHAR *)L"GetTickCount", (WCHAR *)L"GetVersion",
		(WCHAR *)L"GetCurrentProcessId", (WCHAR *)L"GetCurrentThreadId", (WCHAR *)L"GetLastError", (WCHAR *)L"IsMineToo"};
	SIP_DISPATCH_INFO calls;
	BOOL done;
	DWORD error;
	SetLastError(0xbeef);
	done = CryptSIPAddProvider(NULL);
	error = GetLastError();
	note("add nothing %d %lx\n", done, error);
	SetLastError(0xbeef);
	provider.cbStruct = 1;
	done = CryptSIPAddProvider(&provider);
	error = GetLastError();
	note("add short %d %lx\n", done, error);
	provider.cbStruct = sizeof provider;
	provider.pwszGetFuncName = NULL;
	SetLastError(0xbeef);
	done = CryptSIPAddProvider(&provider);
	error = GetLastError();
	note("add without a reader %d %lx\n", done, error);
	provider.pwszGetFuncName = (WCHAR *)L"GetTickCount";
	provider.pwszMagicNumber = (WCHAR *)L"0";
	SetLastError(0xbeef);
	done = CryptSIPAddProvider(&provider);
	error = GetLastError();
	note("add %d %lx\n", done, done ? 0 : error);
	show_subject_keys();
	memset(&calls, 0, sizeof calls);
	calls.cbSize = sizeof calls;
	SetLastError(0xbeef);
	done = CryptSIPLoad(&own_kind, 0, &calls);
	error = GetLastError();
	note("load %d %lx", done, done ? 0 : error);
	const HMODULE library = GetModuleHandleW(L"wintrust.dll");
	note(" %d", (FARPROC)calls.pfGet == GetProcAddress(library, "CryptSIPGetSignedDataMsg"));
	note(" %d", (FARPROC)calls.pfPut == GetProcAddress(library, "CryptSIPPutSignedDataMsg"));
	note(" %d", (FARPROC)calls.pfCreate == GetProcAddress(library, "CryptSIPCreateIndirectData"));
	note(" %d", (FARPROC)calls.pfVerify == GetProcAddress(library, "CryptSIPVerifyIndirectData"));
	note(" %d", (FARPROC)calls.pfRemove == GetProcAddress(library, "CryptSIPRemoveSignedDataMsg"));
	note(" %d %d", calls.pfGet != NULL, calls.pfPut != NULL);
	note(" %d %d", calls.pfCreate != NULL, calls.pfVerify != NULL);
	note(" %d\n", calls.pfRemove != NULL);
	show_call(&calls);
	SetLastError(0xbeef);
	done = CryptSIPLoad(&no_kind, 0, &calls);
	error = GetLastError();
	note("load nobody %d %lx\n", done, error);
	SetLastError(0xbeef);
	done = CryptSIPLoad(NULL, 0, &calls);
	error = GetLastError();
	note("load nothing %d %lx\n", done, error);
	SetLastError(0xbeef);
	done = CryptSIPLoad(&own_kind, 0, NULL);
	error = GetLastError();
	note("load nowhere %d %lx\n", done, error);
	SetLastError(0xbeef);
	done = CryptSIPLoad(&own_kind, 1, &calls);
	error = GetLastError();
	note("load with flags %d %lx\n", done, error);
	SetLastError(0xbeef);
	done = CryptSIPRemoveProvider(&own_kind);
	error = GetLastError();
	note("remove %d %lx\n", done, done ? 0 : error);
	SetLastError(0xbeef);
	done = CryptSIPRemoveProvider(&own_kind);
	error = GetLastError();
	note("remove again %d %lx\n", done, error);
	SetLastError(0xbeef);
	done = CryptSIPRemoveProvider(NULL);
	error = GetLastError();
	note("remove nothing %d %lx\n", done, error);
	note("left:");
	show_key(L"Software\\Microsoft\\Cryptography\\OID\\EncodingType 0\\CryptSIPDllGetSignedDataMsg\\{5A1D2C3B-1111-4222-8333-444455556666}", NULL, 0);
	note("\n");
}
