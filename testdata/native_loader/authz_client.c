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
