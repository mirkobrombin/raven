/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The user's logon session, the power plan, the folders of profiles, the cipher suites and what an image says of itself. The exit code
 * names the first check that failed. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ntsecapi.h>
#include <powrprof.h>
#include <powersetting.h>
#include <userenv.h>
#include <bcrypt.h>
#include <dbghelp.h>

#define SCHANNEL_INTERFACE 0x00010002

static int session(void)
{
	SECURITY_LOGON_SESSION_DATA *data;
	LUID *sessions;
	ULONG count = 0, package = 9;
	HANDLE authority;
	LSA_STRING name = {8, 9, "Kerberos"};
	WCHAR user[257];
	DWORD size = 257;
	if (LsaConnectUntrusted(&authority) || LsaLookupAuthenticationPackage(authority, &name, &package) || package != 2 || LsaDeregisterLogonProcess(authority))
		return 10;
	if (LsaEnumerateLogonSessions(&count, &sessions) || count != 1 || LsaGetLogonSessionData(sessions, &data) || data->Size != sizeof *data)
		return 11;
	if (!GetUserNameW(user, &size) || lstrcmpiW(data->UserName.Buffer, user) || data->LogonType != Interactive || !IsValidSid(data->Sid) || !data->LogonTime.QuadPart || !data->LogonServer.Length)
		return 12;
	LsaFreeReturnBuffer(sessions);
	return LsaFreeReturnBuffer(data) ? 13 : 0;
}

static int settings(void)
{
	GUID *plan;
	WCHAR text[MAX_PATH];
	SYSTEM_POWER_CAPABILITIES capabilities;
	CRYPT_CONTEXT_FUNCTIONS *functions = NULL;
	ULONG size = sizeof text;
	DWORD length = 2;
	if (PowerGetActiveScheme(NULL, &plan) || plan->Data1 != 0x381b4222 || PowerReadFriendlyName(NULL, plan, NULL, NULL, (UCHAR *)text, &size) || lstrcmpW(text, L"Balanced") || LocalFree(plan))
		return 20;
	if (!GetPwrCapabilities(&capabilities))
		return 21;
	if (GetProfilesDirectoryW(text, &length) || GetLastError() != ERROR_INSUFFICIENT_BUFFER || length != 9 || !GetProfilesDirectoryW(text, &length) || lstrcmpW(text, L"C:\\Users"))
		return 22;
	size = 0;
	if (BCryptEnumContextFunctions(CRYPT_LOCAL, L"SSL", SCHANNEL_INTERFACE, &size, &functions) || functions->cFunctions < 5 || !size || lstrcmpW(functions->rgpszFunctions[0], L"TLS_AES_256_GCM_SHA384"))
		return 23;
	BCryptFreeBuffer(functions);
	return 0;
}

static int image(void)
{
	static IMAGEHLP_MODULE64 module = {sizeof module};
	const HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
	const IMAGE_EXPORT_DIRECTORY *exports;
	ULONG size = 0;
	exports = ImageDirectoryEntryToData(kernel, TRUE, IMAGE_DIRECTORY_ENTRY_EXPORT, &size);
	if (!exports || !size || !exports->NumberOfNames || !exports->AddressOfFunctions)
		return 30;
	if (ImageDirectoryEntryToData(kernel, TRUE, 99, &size) || size)
		return 31;
	if (!SymInitialize(GetCurrentProcess(), NULL, TRUE) || !SymGetModuleInfo64(GetCurrentProcess(), (DWORD64)(ULONG_PTR)kernel + 16, &module) || module.BaseOfImage != (DWORD64)(ULONG_PTR)kernel || !module.ImageSize || lstrcmpiA(module.ModuleName, "kernel32"))
		return 32;
	return SymGetModuleInfo64(GetCurrentProcess(), 16, &module) ? 33 : 0;
}

int raven_entry(void)
{
	int failed;
	(void)((failed = session()) || (failed = settings()) || (failed = image()));
	return failed;
}
