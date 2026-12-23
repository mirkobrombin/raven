#include <windows.h>
#include <sddl.h>
#include <authz.h>

/* The access a program works out for its clients with authz.dll: from a token and from an account, with entries that deny, restricted
 * identifiers, parts of an object and conditions of its own. The exit code is the line of the first check that failed. */
#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

static const GUID whole = {1, 0, 0, {0}}, first = {2, 0, 0, {0}}, second = {3, 0, 0, {0}};
static AUTHZ_RESOURCE_MANAGER_HANDLE manager;
static int asked;

static BOOL CALLBACK decide(AUTHZ_CLIENT_CONTEXT_HANDLE client, PACE_HEADER entry, PVOID argument, PBOOL applies)
{
	++asked;
	*applies = *(BOOL *)argument;
	return TRUE;
}

static PSECURITY_DESCRIPTOR describe(const WCHAR *text)
{
	PSECURITY_DESCRIPTOR descriptor = NULL;

	ConvertStringSecurityDescriptorToSecurityDescriptorW(text, SDDL_REVISION_1, &descriptor, NULL);
	return descriptor;
}

/* The rights given for the wanted ones, or the error with its top bit set. */
static DWORD given(AUTHZ_CLIENT_CONTEXT_HANDLE client, PSECURITY_DESCRIPTOR descriptor, ACCESS_MASK wanted)
{
	AUTHZ_ACCESS_REQUEST request = {wanted};
	DWORD mask = 0, error = 0;
	AUTHZ_ACCESS_REPLY reply = {1, &mask, NULL, &error};

	if (!descriptor || !AuthzAccessCheck(0, client, &request, NULL, descriptor, NULL, 0, &reply, NULL))
		return 0xffffffff;
	return error ? error | 0x80000000 : mask;
}

static int check_lists(AUTHZ_CLIENT_CONTEXT_HANDLE guest)
{
	/* The account is S-1-5-21-1-2-3-1001. */
	const PSECURITY_DESCRIPTOR mixed = describe(L"O:SYG:SYD:(D;;0x2;;;S-1-5-21-1-2-3-1001)(A;;0x7;;;WD)");

	CHECK(given(guest, mixed, 1) == 1);
	CHECK(given(guest, mixed, 2) == (0x80000000 | ERROR_ACCESS_DENIED));
	CHECK(given(guest, mixed, MAXIMUM_ALLOWED) == 5);
	CHECK(given(guest, mixed, 0) == (0x80000000 | ERROR_ACCESS_DENIED));
	CHECK(given(guest, mixed, ACCESS_SYSTEM_SECURITY) == (0x80000000 | ERROR_PRIVILEGE_NOT_HELD));
	/* The order of the entries counts, an entry only to hand down does not, and neither does one for somebody else. */
	CHECK(given(guest, describe(L"O:SYG:SYD:(A;;0x7;;;WD)(D;;0x2;;;WD)"), MAXIMUM_ALLOWED) == 7);
	CHECK(given(guest, describe(L"O:SYG:SYD:(A;OICIIO;0x7;;;WD)(A;;0x8;;;S-1-5-21-1-2-3-1002)(A;;0x10;;;AU)"), MAXIMUM_ALLOWED) == 0x10);
	/* An owner reads and changes the list; an object with an empty list is closed to others. */
	CHECK(given(guest, describe(L"O:S-1-5-21-1-2-3-1001G:SYD:"), MAXIMUM_ALLOWED) == (READ_CONTROL | WRITE_DAC));
	CHECK(given(guest, describe(L"O:SYG:SYD:"), MAXIMUM_ALLOWED) == (0x80000000 | ERROR_ACCESS_DENIED));
	return 0;
}

static int check_parts(AUTHZ_CLIENT_CONTEXT_HANDLE guest)
{
	OBJECT_TYPE_LIST types[] = {{0, 0, (GUID *)&whole}, {1, 0, (GUID *)&first}, {1, 0, (GUID *)&second}};
	AUTHZ_ACCESS_REQUEST request = {MAXIMUM_ALLOWED, NULL, types, 3, NULL};
	const PSECURITY_DESCRIPTOR parts = describe(L"O:SYG:SYD:(OD;;0x4;00000003-0000-0000-0000-000000000000;;WD)"
		L"(OA;;0x3;00000002-0000-0000-0000-000000000000;;WD)(OA;;0x6;00000003-0000-0000-0000-000000000000;;WD)(A;;0x8;;;WD)");
	DWORD masks[3] = {0}, errors[3] = {0};
	AUTHZ_ACCESS_REPLY reply = {3, masks, NULL, errors};
	AUTHZ_ACCESS_CHECK_RESULTS_HANDLE results = NULL;

	CHECK(parts && AuthzAccessCheck(0, guest, &request, NULL, parts, NULL, 0, &reply, &results) && results);
	/* Both parts are given 2, so the whole is. */
	CHECK(masks[1] == 0xb && masks[2] == 0xa && masks[0] == 0xa);
	LocalFree(parts);
	request.DesiredAccess = 1;
	CHECK(AuthzCachedAccessCheck(0, results, &request, NULL, &reply));
	CHECK(!errors[1] && masks[1] == 1 && errors[0] == ERROR_ACCESS_DENIED && errors[2] == ERROR_ACCESS_DENIED);
	CHECK(AuthzFreeHandle(results));
	reply.ResultListLength = 2;
	CHECK(!AuthzAccessCheck(0, guest, &request, NULL, describe(L"D:"), NULL, 0, &reply, NULL) && GetLastError() == ERROR_INVALID_PARAMETER);
	return 0;
}

/* Entries about parts, written by functions, read the same as their text. */
static int check_text(PSID everyone)
{
	static const WCHAR text[] = L"D:(OA;CI;0x3;00000002-0000-0000-0000-000000000000;;WD)(OD;;0x4;;00000003-0000-0000-0000-000000000000;WD)";
	const PSECURITY_DESCRIPTOR read = describe(text);
	SECURITY_DESCRIPTOR written;
	BYTE buffer[256];
	const PACL list = (PACL)buffer;
	WCHAR *back = NULL;
	BOOL present, defaulted;
	PACL dacl;

	CHECK(InitializeAcl(list, sizeof buffer, ACL_REVISION_DS));
	CHECK(AddAccessAllowedObjectAce(list, ACL_REVISION_DS, CONTAINER_INHERIT_ACE, 3, (GUID *)&first, NULL, everyone));
	CHECK(AddAccessDeniedObjectAce(list, ACL_REVISION_DS, 0, 4, NULL, (GUID *)&second, everyone));
	CHECK(InitializeSecurityDescriptor(&written, SECURITY_DESCRIPTOR_REVISION) && SetSecurityDescriptorDacl(&written, TRUE, list, FALSE));
	CHECK(ConvertSecurityDescriptorToStringSecurityDescriptorW(&written, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &back, NULL) && !lstrcmpW(back, text));
	LocalFree(back);
	CHECK(read && GetSecurityDescriptorDacl(read, &present, &dacl, &defaulted) && present && dacl->AclRevision == ACL_REVISION_DS && dacl->AceCount == 2);
	CHECK(ConvertSecurityDescriptorToStringSecurityDescriptorW(read, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &back, NULL) && !lstrcmpW(back, text));
	LocalFree(back);
	CHECK(!describe(L"D:(A;;0x3;00000002-0000-0000-0000-000000000000;;WD)"));
	CHECK(InitializeAcl(list, 16, ACL_REVISION) && !AddAccessAllowedAce(list, ACL_REVISION, 1, everyone) && GetLastError() == ERROR_ALLOTTED_SPACE_EXCEEDED);
	return 0;
}

static int check_condition(AUTHZ_CLIENT_CONTEXT_HANDLE guest, PSID everyone)
{
	BYTE buffer[128];
	const PACL list = (PACL)buffer;
	SECURITY_DESCRIPTOR descriptor;
	BOOL answer = TRUE;
	AUTHZ_ACCESS_REQUEST request = {4, NULL, NULL, 0, &answer};
	DWORD mask, error;
	AUTHZ_ACCESS_REPLY reply = {1, &mask, NULL, &error};
	ACE_HEADER *entry;

	CHECK(InitializeAcl(list, sizeof buffer, ACL_REVISION) && AddAccessAllowedAceEx(list, ACL_REVISION, 0, 4, everyone) && GetAce(list, 0, (void **)&entry));
	entry->AceType = ACCESS_ALLOWED_CALLBACK_ACE_TYPE;
	CHECK(InitializeSecurityDescriptor(&descriptor, SECURITY_DESCRIPTOR_REVISION) && SetSecurityDescriptorDacl(&descriptor, TRUE, list, FALSE));
	CHECK(AuthzAccessCheck(0, guest, &request, NULL, &descriptor, NULL, 0, &reply, NULL) && !error && mask == 4 && asked == 1);
	answer = FALSE;
	CHECK(AuthzAccessCheck(0, guest, &request, NULL, &descriptor, NULL, 0, &reply, NULL) && error == ERROR_ACCESS_DENIED && !mask && asked == 2);
	return 0;
}

int raven_entry(void)
{
	const LUID identifier = {7, 0};
	AUTHZ_CLIENT_CONTEXT_HANDLE guest, own, bounded;
	BYTE buffer[1024], everyone_sid[SECURITY_MAX_SID_SIZE];
	SID_AND_ATTRIBUTES restricted = {everyone_sid, 0};
	DWORD size = sizeof everyone_sid;
	HANDLE token;
	PSID account;
	LUID kept;
	int line;

	CHECK(CreateWellKnownSid(WinWorldSid, NULL, everyone_sid, &size) && ConvertStringSidToSidW(L"S-1-5-21-1-2-3-1001", &account));
	CHECK(AuthzInitializeResourceManager(AUTHZ_RM_FLAG_NO_AUDIT, decide, NULL, NULL, L"test", &manager));
	CHECK(AuthzInitializeContextFromSid(0, account, manager, NULL, identifier, NULL, &guest));
	CHECK(!AuthzGetInformationFromContext(guest, AuthzContextInfoUserSid, 0, &size, NULL) && GetLastError() == ERROR_INSUFFICIENT_BUFFER);
	CHECK(AuthzGetInformationFromContext(guest, AuthzContextInfoUserSid, sizeof buffer, &size, buffer) && EqualSid(((TOKEN_USER *)buffer)->User.Sid, account));
	CHECK(AuthzGetInformationFromContext(guest, AuthzContextInfoIdentifier, sizeof kept, &size, &kept) && kept.LowPart == 7);
	CHECK(AuthzGetInformationFromContext(guest, AuthzContextInfoGroupsSids, sizeof buffer, &size, buffer) && ((TOKEN_GROUPS *)buffer)->GroupCount == 3);
	line = check_lists(guest);
	if (!line)
		line = check_text(everyone_sid);
	if (!line)
		line = check_parts(guest);
	if (!line)
		line = check_condition(guest, everyone_sid);
	if (line)
		return line;
	/* What a client is given ends where its restricted identifiers are given nothing. */
	CHECK(AuthzAddSidsToContext(guest, NULL, 0, &restricted, 1, &bounded));
	CHECK(given(bounded, describe(L"O:SYG:SYD:(A;;0x1;;;WD)(A;;0x2;;;S-1-5-21-1-2-3-1001)"), MAXIMUM_ALLOWED) == 1);
	CHECK(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token));
	CHECK(AuthzInitializeContextFromToken(0, token, manager, NULL, identifier, NULL, &own));
	CHECK(given(own, describe(L"O:SYG:SYD:(A;;0x20;;;IU)(A;;0x40;;;S-1-5-21-1-2-3-1001)"), 0x20) == 0x20);
	CHECK(AuthzFreeContext(own) && AuthzFreeContext(bounded) && AuthzFreeContext(guest) && AuthzFreeResourceManager(manager));
	return 0;
}
