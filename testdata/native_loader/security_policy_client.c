/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Whole security descriptors, those that stay with files, the rights a list gives, the local policy and its secrets, the cryptographic
 * providers and the services. The exit code names the first check that failed. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <aclapi.h>
#include <ntsecapi.h>
#include <sddl.h>
#include <wincrypt.h>

static union {
	SECURITY_DESCRIPTOR head;
	ENUM_SERVICE_STATUSW services[1];
	BYTE bytes[16384];
} buffer, absolute;
static BYTE owner[128], group[128], list[1024], system_list[128];

static int descriptors(void)
{
	DWORD needed = 0, sizes[5] = {sizeof absolute, sizeof list, sizeof system_list, sizeof owner, sizeof group};
	BOOL present, defaulted;
	PACL dacl = NULL;
	PSID who = NULL;
	if (GetFileSecurityW(L"C:\\Windows", OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, NULL, 0, &needed) || GetLastError() != ERROR_INSUFFICIENT_BUFFER || needed > sizeof buffer)
		return 10;
	if (!GetFileSecurityW(L"C:\\Windows", OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &buffer, sizeof buffer, &needed) || GetSecurityDescriptorLength(&buffer) != needed)
		return 11;
	if (!GetSecurityDescriptorOwner(&buffer, &who, &defaulted) || !who || !GetSecurityDescriptorGroup(&buffer, &who, &defaulted) || who || !GetSecurityDescriptorDacl(&buffer, &present, &dacl, &defaulted) || !present || !dacl->AceCount)
		return 12;
	if (GetFileSecurityW(L"C:\\No such file", OWNER_SECURITY_INFORMATION, &buffer, sizeof buffer, &needed) || GetLastError() != ERROR_FILE_NOT_FOUND)
		return 13;
	if (!GetFileSecurityW(L"C:\\Windows", 7, &buffer, sizeof buffer, &needed) || !MakeAbsoluteSD(&buffer, &absolute, &sizes[0], (PACL)list, &sizes[1], (PACL)system_list, &sizes[2], owner, &sizes[3], group, &sizes[4]))
		return 14;
	if (!IsValidSecurityDescriptor(&absolute) || absolute.head.Owner != owner || absolute.head.Dacl != (PACL)list || sizes[2])
		return 15;
	if (!GetKernelObjectSecurity(GetCurrentProcess(), OWNER_SECURITY_INFORMATION, &buffer, sizeof buffer, &needed) || !SetKernelObjectSecurity(GetCurrentProcess(), OWNER_SECURITY_INFORMATION, &buffer))
		return 16;
	return 0;
}

/* Whether a file's own list reads so. */
static BOOL reads(const WCHAR *path, const WCHAR *wanted)
{
	PSECURITY_DESCRIPTOR held = NULL;
	WCHAR *text = NULL;
	const BOOL same = !GetNamedSecurityInfoW((WCHAR *)path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, NULL, NULL, NULL, NULL, &held) &&
		ConvertSecurityDescriptorToStringSecurityDescriptorW(held, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &text, NULL) && !lstrcmpW(text, wanted);
	LocalFree(text);
	LocalFree(held);
	return same;
}

static DWORD change(const WCHAR *path, const WCHAR *text, SECURITY_INFORMATION how)
{
	PSECURITY_DESCRIPTOR given;
	BOOL present, defaulted;
	PACL dacl = NULL;
	DWORD status;
	if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(text, SDDL_REVISION_1, &given, NULL) || !GetSecurityDescriptorDacl(given, &present, &dacl, &defaulted))
		return ~0u;
	status = SetNamedSecurityInfoW((WCHAR *)path, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | how, NULL, NULL, dacl, NULL);
	LocalFree(given);
	return status;
}

/* The lists of files stay with them, and what a folder passes on follows the folder's. */
static int kept_lists(void)
{
	static const WCHAR folder[] = L"C:\\raven-kept", file[] = L"C:\\raven-kept\\file.txt", inner[] = L"C:\\raven-kept\\inner";
	SECURITY_ATTRIBUTES attributes = {sizeof attributes};
	PSECURITY_DESCRIPTOR given;
	HANDLE handle;
	int failed = 0;
	if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;OICI;FA;;;WD)", SDDL_REVISION_1, &attributes.lpSecurityDescriptor, NULL) ||
		!CreateDirectoryW(folder, &attributes) || !CreateDirectoryW(inner, NULL))
		return 60;
	handle = CreateFileW(file, GENERIC_WRITE | WRITE_DAC | READ_CONTROL, 0, NULL, CREATE_NEW, 0, NULL);
	if (!reads(folder, L"D:P(A;OICI;FA;;;WD)") || !reads(file, L"D:AI(A;ID;FA;;;WD)") || !reads(inner, L"D:AI(A;OICIID;FA;;;WD)"))
		failed = 61;
	else if (change(file, L"D:(A;;FR;;;BU)", 0) || !reads(file, L"D:AI(A;;FR;;;BU)(A;ID;FA;;;WD)"))
		failed = 62;
	else if (change(folder, L"D:(A;OICI;FR;;;BA)(A;CIIO;FA;;;CO)", PROTECTED_DACL_SECURITY_INFORMATION) || !reads(file, L"D:AI(A;;FR;;;BU)(A;ID;FR;;;BA)"))
		failed = 63;
	else if (change(file, L"D:(A;ID;FX;;;BU)", PROTECTED_DACL_SECURITY_INFORMATION) || !reads(file, L"D:P(A;;FX;;;BU)"))
		failed = 64;
	else if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(D;;FW;;;WD)", SDDL_REVISION_1, &given, NULL) ||
		!SetKernelObjectSecurity(handle, DACL_SECURITY_INFORMATION, given) || !reads(file, L"D:(D;;FW;;;WD)") || LocalFree(given))
		failed = 65;
	else if (change(L"C:\\raven-kept\\none.txt", L"D:(A;;FR;;;BU)", 0) != ERROR_FILE_NOT_FOUND)
		failed = 66;
	CloseHandle(handle);
	LocalFree(attributes.lpSecurityDescriptor);
	return DeleteFileW(file) && RemoveDirectoryW(inner) && RemoveDirectoryW(folder) ? failed : failed ? failed : 67;
}

static int rights(void)
{
	SID_IDENTIFIER_AUTHORITY world = SECURITY_WORLD_SID_AUTHORITY;
	PSID everyone, account;
	TRUSTEEW trustee = {0};
	ACCESS_MASK mask = 0;
	DWORD size = sizeof group;
	if (!AllocateAndInitializeSid(&world, 1, SECURITY_WORLD_RID, 0, 0, 0, 0, 0, 0, 0, &everyone) || !InitializeAcl((PACL)list, sizeof list, ACL_REVISION))
		return 20;
	if (!AddAccessDeniedAce((PACL)list, ACL_REVISION, FILE_WRITE_DATA, everyone) || !AddAccessAllowedAce((PACL)list, ACL_REVISION, FILE_READ_DATA | FILE_WRITE_DATA, everyone))
		return 21;
	trustee.TrusteeForm = TRUSTEE_IS_SID;
	trustee.ptstrName = everyone;
	if (GetEffectiveRightsFromAclW((PACL)list, &trustee, &mask) || mask != FILE_READ_DATA)
		return 22;
	if (!ConvertStringSidToSidW(L"S-1-5-21-1-2-3-500", &account) || !GetWindowsAccountDomainSid(account, group, &size) || *GetSidSubAuthorityCount(group) != 4)
		return 23;
	return GetWindowsAccountDomainSid(everyone, group, &size) ? 24 : 0;
}

static int policy(void)
{
	LSA_OBJECT_ATTRIBUTES attributes = {sizeof attributes};
	LSA_HANDLE handle;
	POLICY_ACCOUNT_DOMAIN_INFO *domain;
	LSA_UNICODE_STRING name = {8, 10, L"Test"}, secret = {12, 14, L"secret"}, *kept;
	WCHAR computer[MAX_COMPUTERNAME_LENGTH + 1];
	DWORD size = MAX_COMPUTERNAME_LENGTH + 1;
	if (LsaOpenPolicy(NULL, &attributes, POLICY_VIEW_LOCAL_INFORMATION, &handle) || LsaQueryInformationPolicy(handle, PolicyAccountDomainInformation, (void **)&domain))
		return 30;
	if (!GetComputerNameW(computer, &size) || domain->DomainName.Length != size * 2 || !IsValidSid(domain->DomainSid) || LsaFreeMemory(domain))
		return 31;
	if (LsaStorePrivateData(handle, &name, &secret) || LsaRetrievePrivateData(handle, &name, &kept) || kept->Length != 12 || lstrcmpW(kept->Buffer, L"secret") || LsaFreeMemory(kept))
		return 32;
	if (LsaStorePrivateData(handle, &name, NULL) || !LsaRetrievePrivateData(handle, &name, &kept))
		return 33;
	return LsaClose(handle) ? 34 : 0;
}

static int providers(void)
{
	WCHAR name[128];
	DWORD type = 0, size = 0, count = 0;
	if (!CryptEnumProvidersW(0, NULL, 0, &type, NULL, &size) || type != PROV_RSA_FULL || size > sizeof name || !CryptEnumProvidersW(0, NULL, 0, &type, name, &size) || (DWORD)(lstrlenW(name) + 1) * 2 != size)
		return 40;
	for (size = sizeof name; CryptEnumProviderTypesW(count, NULL, 0, &type, name, &size); size = sizeof name)
		++count;
	return count == 2 && type == PROV_RSA_AES && GetLastError() == ERROR_NO_MORE_ITEMS ? 0 : 41;
}

static int services(void)
{
	WCHAR key[64], path[] = L"C:\\service.exe";
	DWORD needed = 0, count = 0, resume = 0, size = 64;
	const SC_HANDLE manager = OpenSCManagerW(NULL, NULL, SC_MANAGER_ALL_ACCESS);
	const SC_HANDLE service = CreateServiceW(manager, L"RavenListed", L"Raven listed service", SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS, SERVICE_DEMAND_START, SERVICE_ERROR_NORMAL, path, NULL, NULL, NULL, NULL, NULL);
	int found = 0;
	if (!service)
		return 50;
	if (!GetServiceKeyNameW(manager, L"Raven listed service", key, &size) || lstrcmpW(key, L"RavenListed"))
		return 51;
	if (EnumServicesStatusW(manager, SERVICE_WIN32, SERVICE_STATE_ALL, NULL, 0, &needed, &count, &resume) || GetLastError() != ERROR_MORE_DATA || !needed || needed > sizeof buffer)
		return 52;
	resume = 0;
	if (!EnumServicesStatusW(manager, SERVICE_WIN32, SERVICE_STATE_ALL, buffer.services, sizeof buffer, &needed, &count, &resume))
		return 53;
	for (DWORD at = 0; at < count; ++at)
		found |= !lstrcmpW(buffer.services[at].lpServiceName, L"RavenListed") && buffer.services[at].ServiceStatus.dwCurrentState == SERVICE_STOPPED;
	return found && DeleteService(service) && CloseServiceHandle(service) && CloseServiceHandle(manager) ? 0 : 54;
}

int raven_entry(void)
{
	int failed;
	(void)((failed = descriptors()) || (failed = kept_lists()) || (failed = rights()) || (failed = policy()) || (failed = providers()) || (failed = services()));
	return failed;
}
