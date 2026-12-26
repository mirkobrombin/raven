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

static void show_kind(const char *name, const void *data, DWORD size, BOOL catalog)
{
	WCHAR folder[MAX_PATH], path[MAX_PATH];
	GUID kind;
	DWORD written;
	GetTempPathW(MAX_PATH, folder);
	GetTempFileNameW(folder, L"sip", 0, path);
	HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	WriteFile(file, data, size, &written, NULL);
	CloseHandle(file);
	memset(&kind, 0x11, sizeof kind);
	SetLastError(0xbeef);
	BOOL done = catalog ? CryptSIPRetrieveSubjectGuidForCatalogFile(path, NULL, &kind) : CryptSIPRetrieveSubjectGuid(path, NULL, &kind);
	DWORD error = GetLastError();
	note("%s: %d %lx", name, done, done ? 0 : error);
	show_id(&kind);
	file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	memset(&kind, 0x11, sizeof kind);
	SetLastError(0xbeef);
	done = catalog ? CryptSIPRetrieveSubjectGuidForCatalogFile(NULL, file, &kind) : CryptSIPRetrieveSubjectGuid(NULL, file, &kind);
	error = GetLastError();
	note(" open: %d %lx", done, done ? 0 : error);
	show_id(&kind);
	note(" at %lu\n", SetFilePointer(file, 0, NULL, FILE_CURRENT));
	CloseHandle(file);
	DeleteFileW(path);
}

static void show_kinds(void)
{
	static const BYTE cabinet[64] = "MSCF", archive[64] = "PK\3\4", compound[64] = {0xd0, 0xcf, 0x11, 0xe0, 0xa1, 0xb1, 0x1a, 0xe1}, java[64] = {0xca, 0xfe, 0xba, 0xbe},
		old_program[128] = "MZ", list[64] = {0x30, 0x3e, 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x07, 0x02, 0xa0, 0x2f}, text[64] = "Hello World, this is nothing";
	static BYTE program[2048];
	GUID kind;
	IMAGE_DOS_HEADER *const start = (IMAGE_DOS_HEADER *)program;
	IMAGE_NT_HEADERS64 *const head = (IMAGE_NT_HEADERS64 *)(program + 0x80);
	start->e_magic = IMAGE_DOS_SIGNATURE;
	start->e_lfanew = 0x80;
	head->Signature = IMAGE_NT_SIGNATURE;
	head->FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64;
	head->FileHeader.SizeOfOptionalHeader = sizeof head->OptionalHeader;
	head->OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC;
	head->OptionalHeader.NumberOfRvaAndSizes = 16;
	for (int catalog = 0; catalog < 2; ++catalog) {
		show_kind("empty", "", 0, catalog);
		show_kind("three", "MZ", 3, catalog);
		show_kind("four", "MSCF", 4, catalog);
		show_kind("cabinet", cabinet, sizeof cabinet, catalog);
		show_kind("archive", archive, sizeof archive, catalog);
		show_kind("compound", compound, sizeof compound, catalog);
		show_kind("java", java, sizeof java, catalog);
		show_kind("old program", old_program, sizeof old_program, catalog);
		show_kind("program", program, sizeof program, catalog);
		show_kind("list", list, sizeof list, catalog);
		show_kind("text", text, sizeof text, catalog);
	}
	SetLastError(0xbeef);
	BOOL done = CryptSIPRetrieveSubjectGuid(NULL, NULL, &kind);
	DWORD error = GetLastError();
	note("no file %d %lx\n", done, error);
	SetLastError(0xbeef);
	done = CryptSIPRetrieveSubjectGuid(L"c:\\no\\such.file", NULL, &kind);
	error = GetLastError();
	note("missing file %d %lx\n", done, error);
	SetLastError(0xbeef);
	done = CryptSIPRetrieveSubjectGuid(L"c:\\no\\such.file", NULL, NULL);
	error = GetLastError();
	note("no place %d %lx\n", done, error);
}

static void show_action_keys(void)
{
	static const WCHAR *const steps[] = {L"Initialization", L"Message", L"Signature", L"Certificate", L"CertCheck", L"FinalPolicy", L"DiagnosticPolicy", L"Cleanup"};
	static const WCHAR *const names[] = {L"$DLL", L"$Function"};
	for (int at = 0; at < ARRAYSIZE(steps); ++at) {
		WCHAR path[200];
		wsprintfW(path, L"Software\\Microsoft\\Cryptography\\Providers\\Trust\\%s\\{5A1D2C3B-1111-4222-8333-444455556666}", steps[at]);
		note("%S:", steps[at]);
		show_key(path, names, ARRAYSIZE(names));
		note("\n");
	}
}

static CRYPT_TRUST_REG_ENTRY step(const WCHAR *name)
{
	const CRYPT_TRUST_REG_ENTRY entry = {sizeof entry, (WCHAR *)(name ? L"kernel32.dll" : NULL), (WCHAR *)name};
	return entry;
}

static void show_actions(void)
{
	CRYPT_REGISTER_ACTIONID steps = {sizeof steps, step(L"GetTickCount"), step(L"GetVersion"), step(NULL), step(L"GetLastError"), step(NULL), step(L"GetCurrentThreadId"),
		step(NULL), step(L"GetCurrentProcessId")};
	CRYPT_PROVIDER_FUNCTIONS calls;
	BOOL done;
	DWORD error;
	SetLastError(0xbeef);
	done = WintrustAddActionID(NULL, 0, &steps);
	error = GetLastError();
	note("action without a name %d %lx\n", done, error);
	SetLastError(0xbeef);
	done = WintrustAddActionID(&own_kind, 0, NULL);
	error = GetLastError();
	note("action without steps %d %lx\n", done, error);
	SetLastError(0xbeef);
	done = WintrustAddActionID(&own_kind, WT_ADD_ACTION_ID_RET_RESULT_FLAG, NULL);
	error = GetLastError();
	note("action without steps told %d %lx\n", done, error);
	SetLastError(0xbeef);
	steps.cbStruct = 1;
	done = WintrustAddActionID(&own_kind, WT_ADD_ACTION_ID_RET_RESULT_FLAG, &steps);
	error = GetLastError();
	note("action short %d %lx\n", done, error);
	steps.cbStruct = sizeof steps;
	SetLastError(0xbeef);
	done = WintrustAddActionID(&own_kind, WT_ADD_ACTION_ID_RET_RESULT_FLAG, &steps);
	error = GetLastError();
	note("action %d %lx\n", done, done ? 0 : error);
	show_action_keys();
	memset(&calls, 0, sizeof calls);
	calls.cbStruct = sizeof calls;
	const HMODULE library = GetModuleHandleW(L"kernel32.dll");
	SetLastError(0xbeef);
	done = WintrustLoadFunctionPointers(&own_kind, &calls);
	error = GetLastError();
	note("steps %d %lx", done, done ? 0 : error);
	note(" %d", (FARPROC)calls.pfnInitialize == GetProcAddress(library, "GetTickCount"));
	note(" %d", (FARPROC)calls.pfnObjectTrust == GetProcAddress(library, "GetVersion"));
	note(" %d", calls.pfnSignatureTrust != NULL);
	note(" %d", (FARPROC)calls.pfnCertificateTrust == GetProcAddress(library, "GetLastError"));
	note(" %d %d", calls.pfnCertCheckPolicy != NULL, calls.pfnTestFinalPolicy != NULL);
	note(" %d", (FARPROC)calls.pfnFinalPolicy == GetProcAddress(library, "GetCurrentThreadId"));
	note(" %d", (FARPROC)calls.pfnCleanupPolicy == GetProcAddress(library, "GetCurrentProcessId"));
	note(" %d %d", calls.pfnAlloc != NULL, calls.pfnFree != NULL);
	note(" %d %d", calls.pfnAddStore2Chain != NULL, calls.pfnAddSgnr2Chain != NULL);
	note(" %d %d", calls.pfnAddCert2Chain != NULL, calls.pfnAddPrivData2Chain != NULL);
	note(" %d\n", calls.psUIpfns != NULL);
	calls.cbStruct = 0;
	SetLastError(0xbeef);
	done = WintrustLoadFunctionPointers(&own_kind, &calls);
	error = GetLastError();
	note("steps short %d %lx\n", done, error);
	calls.cbStruct = sizeof calls;
	SetLastError(0xbeef);
	done = WintrustLoadFunctionPointers(&own_kind, NULL);
	error = GetLastError();
	note("steps nowhere %d %lx\n", done, error);
	SetLastError(0xbeef);
	done = WintrustLoadFunctionPointers(&no_kind, &calls);
	error = GetLastError();
	note("steps of nobody %d %lx\n", done, error);
	memset(&calls, 0, sizeof calls);
	calls.cbStruct = sizeof calls;
	done = WintrustLoadFunctionPointers(&generic, &calls);
	note("steps of files %d", done);
	note(" %d %d", calls.pfnInitialize != NULL, calls.pfnObjectTrust != NULL);
	note(" %d %d", calls.pfnSignatureTrust != NULL, calls.pfnCertificateTrust != NULL);
	note(" %d %d", calls.pfnFinalPolicy != NULL, calls.pfnCertCheckPolicy != NULL);
	note(" %d %d\n", calls.pfnTestFinalPolicy != NULL, calls.pfnCleanupPolicy != NULL);
	SetLastError(0xbeef);
	done = WintrustRemoveActionID(&own_kind);
	error = GetLastError();
	note("action removed %d %lx\n", done, done ? 0 : error);
	SetLastError(0xbeef);
	done = WintrustRemoveActionID(&own_kind);
	error = GetLastError();
	note("action removed again %d %lx\n", done, error);
	SetLastError(0xbeef);
	done = WintrustRemoveActionID(NULL);
	error = GetLastError();
	note("nothing removed %d %lx\n", done, error);
	note("left:");
	show_key(L"Software\\Microsoft\\Cryptography\\Providers\\Trust\\Initialization\\{5A1D2C3B-1111-4222-8333-444455556666}", NULL, 0);
	note("\n");
}

static void show_usages(void)
{
	static const WCHAR *const names[] = {L"DefaultId", L"$DLL", L"CallbackAllocFunction", L"CallbackFreeFunction"};
	CRYPT_PROVIDER_REGDEFUSAGE usage = {sizeof usage, &own_kind, NULL, NULL, NULL};
	CRYPT_PROVIDER_DEFUSAGE found = {sizeof found};
	BOOL done;
	DWORD error;
	SetLastError(0xbeef);
	done = WintrustAddDefaultForUsage(NULL, &usage);
	error = GetLastError();
	note("usage without a name %d %lx\n", done, error);
	SetLastError(0xbeef);
	done = WintrustAddDefaultForUsage("1.2.3.4.5.6.7", NULL);
	error = GetLastError();
	note("usage without anything %d %lx\n", done, error);
	usage.cbStruct = 0;
	SetLastError(0xbeef);
	done = WintrustAddDefaultForUsage("1.2.3.4.5.6.7", &usage);
	error = GetLastError();
	note("usage short %d %lx\n", done, error);
	usage.cbStruct = sizeof usage;
	SetLastError(0xbeef);
	done = WintrustAddDefaultForUsage("1.2.3.4.5.6.7", &usage);
	error = GetLastError();
	note("usage %d %lx", done, done ? 0 : error);
	show_key(L"Software\\Microsoft\\Cryptography\\Providers\\Trust\\Usages\\1.2.3.4.5.6.7", names, ARRAYSIZE(names));
	note("\n");
	SetLastError(0xbeef);
	done = WintrustGetDefaultForUsage(DWACTION_ALLOCANDFILL, "1.2.3.4.5.6.7", &found);
	error = GetLastError();
	note("usage found %d %lx", done, done ? 0 : error);
	show_id(&found.gActionID);
	note(" %d %d\n", found.pDefPolicyCallbackData != NULL, found.pDefSIPClientData != NULL);
	note("usage freed %d\n", WintrustGetDefaultForUsage(DWACTION_FREE, "1.2.3.4.5.6.7", &found));
	SetLastError(0xbeef);
	done = WintrustGetDefaultForUsage(DWACTION_ALLOCANDFILL, "1.2.3.4.5.6.8", &found);
	error = GetLastError();
	note("usage of nobody %d %lx\n", done, error);
	usage.pwszDllName = (WCHAR *)L"kernel32.dll";
	usage.pwszLoadCallbackDataFunctionName = (char *)"GetTickCount";
	usage.pwszFreeCallbackDataFunctionName = (char *)"GetVersion";
	done = WintrustAddDefaultForUsage("1.2.3.4.5.6.7", &usage);
	note("usage with a library %d", done);
	show_key(L"Software\\Microsoft\\Cryptography\\Providers\\Trust\\Usages\\1.2.3.4.5.6.7", names, ARRAYSIZE(names));
	note("\n");
	RegDeleteKeyW(HKEY_LOCAL_MACHINE, L"Software\\Microsoft\\Cryptography\\Providers\\Trust\\Usages\\1.2.3.4.5.6.7");
}

static void show_settings(void)
{
	DWORD flags = 7, again = 7;
	WintrustGetRegPolicyFlags(&flags);
	note("settings %lx\n", flags);
	BOOL done = WintrustSetRegPolicyFlags(flags | WTPF_TRUSTTEST);
	WintrustGetRegPolicyFlags(&again);
	note("settings changed %d %lx\n", done, again);
	done = WintrustSetRegPolicyFlags(flags);
	WintrustGetRegPolicyFlags(&again);
	note("settings back %d %lx\n", done, again);
}

void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	show_subjects();
	show_kinds();
	show_actions();
	show_usages();
	show_settings();
	measured_end();
}
