#define CRYPT_OID_INFO_HAS_EXTRA_FIELDS
#include <windows.h>
#include <wincrypt.h>

/* The functions and the descriptions of object identifiers that programs add to the system: what is handed over, what is registered for other
 * programs, and how both are found and listed. The exit code is the line of the first check that failed. */
#define CHECK(condition) do { if (!(condition)) ExitProcess(__LINE__); } while (0)

#define KIND "GetCurrentProcessId"
#define NUMBER ((LPCSTR)77)

static int one, two;

static void check_installed(void)
{
	const CRYPT_OID_FUNC_ENTRY first[] = {{"1.2.3", &one}, {CRYPT_DEFAULT_OID, &one}}, second[] = {{"1.2.3", &two}, {NUMBER, &two}, {CRYPT_DEFAULT_OID, &two}};
	const HCRYPTOIDFUNCSET set = CryptInitOIDFunctionSet("RavenInstalled", 0);
	HCRYPTOIDFUNCADDR held;
	void *function;

	CHECK(set && CryptInitOIDFunctionSet("RavenInstalled", 0) == set);
	CHECK(!CryptGetOIDFunctionAddress(set, X509_ASN_ENCODING, "1.2.3", 0, &function, &held) && GetLastError() == ERROR_FILE_NOT_FOUND && !function && !held);
	CHECK(CryptInstallOIDFunctionAddress(NULL, X509_ASN_ENCODING, "RavenInstalled", 2, first, 0));
	CHECK(CryptGetOIDFunctionAddress(set, X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, "1.2.3", 0, &function, &held) && function == &one);
	CHECK(CryptFreeOIDFunctionAddress(held, 0));
	CHECK(!CryptGetOIDFunctionAddress(set, PKCS_7_ASN_ENCODING, "1.2.3", 0, &function, &held));
	CHECK(CryptInstallOIDFunctionAddress(NULL, X509_ASN_ENCODING, "RavenInstalled", 3, second, CRYPT_INSTALL_OID_FUNC_BEFORE_FLAG));
	CHECK(CryptGetOIDFunctionAddress(set, X509_ASN_ENCODING, "1.2.3", CRYPT_GET_INSTALLED_OID_FUNC_FLAG, &function, &held) && function == &two);
	CHECK(CryptFreeOIDFunctionAddress(held, 0));
	CHECK(CryptGetOIDFunctionAddress(set, X509_ASN_ENCODING, "#77", 0, &function, &held) && function == &two && CryptFreeOIDFunctionAddress(held, 0));
	held = NULL;
	CHECK(CryptGetDefaultOIDFunctionAddress(set, X509_ASN_ENCODING, NULL, 0, &function, &held) && function == &two);
	CHECK(CryptGetDefaultOIDFunctionAddress(set, X509_ASN_ENCODING, NULL, 0, &function, &held) && function == &one);
	CHECK(!CryptGetDefaultOIDFunctionAddress(set, X509_ASN_ENCODING, NULL, 0, &function, &held) && !held);
}

/* Counts the functions listed and stops at the one with a value of its own. */
static BOOL WINAPI listed(DWORD encoding, LPCSTR name, LPCSTR oid, DWORD count, const DWORD *kinds, LPCWSTR const *names, const BYTE *const *data,
	const DWORD *sizes, void *argument)
{
	DWORD index;

	CHECK(encoding == X509_ASN_ENCODING && !lstrcmpA(name, KIND));
	++*(DWORD *)argument;
	for (index = 0; index < count; ++index)
		if (!lstrcmpW(names[index], L"Mine")) {
			CHECK(!lstrcmpA(oid, "#77") && kinds[index] == REG_DWORD && sizes[index] == 4 && *(const DWORD *)data[index] == 5);
			return FALSE;
		}
	return TRUE;
}

static void check_registered(void)
{
	const HCRYPTOIDFUNCSET set = CryptInitOIDFunctionSet(KIND, 0);
	const HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
	const DWORD five = 5;
	DWORD count = 0, size, kind, value;
	HCRYPTOIDFUNCADDR held;
	void *function;
	WCHAR list[64];

	CHECK(CryptRegisterOIDFunction(X509_ASN_ENCODING, KIND, "1.2.3", L"kernel32.dll", NULL));
	CHECK(CryptRegisterOIDFunction(X509_ASN_ENCODING, KIND, NUMBER, L"kernel32.dll", "GetTickCount"));
	CHECK(CryptGetOIDFunctionAddress(set, X509_ASN_ENCODING, "1.2.3", 0, &function, &held) && function == (void *)GetProcAddress(kernel, KIND));
	CHECK(CryptFreeOIDFunctionAddress(held, 0));
	CHECK(CryptGetOIDFunctionAddress(set, X509_ASN_ENCODING, NUMBER, 0, &function, &held) && function == (void *)GetProcAddress(kernel, "GetTickCount"));
	CHECK(CryptFreeOIDFunctionAddress(held, 0));
	CHECK(!CryptGetOIDFunctionAddress(set, X509_ASN_ENCODING, NUMBER, CRYPT_GET_INSTALLED_OID_FUNC_FLAG, &function, &held));
	CHECK(CryptSetOIDFunctionValue(X509_ASN_ENCODING, KIND, NUMBER, L"Mine", REG_DWORD, (const BYTE *)&five, sizeof five));
	size = sizeof value;
	CHECK(CryptGetOIDFunctionValue(X509_ASN_ENCODING, KIND, NUMBER, L"Mine", &kind, (BYTE *)&value, &size) && kind == REG_DWORD && value == 5);
	CHECK(CryptEnumOIDFunction(X509_ASN_ENCODING, KIND, "1.2.3", 0, &count, listed) && count == 1);
	count = 0;
	CHECK(!CryptEnumOIDFunction(CRYPT_MATCH_ANY_ENCODING_TYPE, KIND, NULL, 0, &count, listed) && count);
	CHECK(CryptUnregisterOIDFunction(X509_ASN_ENCODING, KIND, "1.2.3") && !CryptUnregisterOIDFunction(X509_ASN_ENCODING, KIND, "1.2.3"));
	CHECK(GetLastError() == ERROR_FILE_NOT_FOUND && CryptUnregisterOIDFunction(X509_ASN_ENCODING, KIND, NUMBER));

	size = ARRAYSIZE(list);
	CHECK(CryptGetDefaultOIDDllList(set, X509_ASN_ENCODING, list, &size) && size == 1 && !list[0]);
	CHECK(CryptRegisterDefaultOIDFunction(X509_ASN_ENCODING, KIND, CRYPT_REGISTER_LAST_INDEX, L"last.dll"));
	CHECK(CryptRegisterDefaultOIDFunction(X509_ASN_ENCODING, KIND, CRYPT_REGISTER_FIRST_INDEX, L"kernel32.dll"));
	CHECK(!CryptRegisterDefaultOIDFunction(X509_ASN_ENCODING, KIND, CRYPT_REGISTER_LAST_INDEX, L"last.dll") && GetLastError() == ERROR_FILE_EXISTS);
	CHECK(CryptGetDefaultOIDDllList(set, X509_ASN_ENCODING, NULL, &size) && size == 23);
	size = 22;
	CHECK(!CryptGetDefaultOIDDllList(set, X509_ASN_ENCODING, list, &size) && GetLastError() == ERROR_MORE_DATA && size == 23);
	CHECK(CryptGetDefaultOIDDllList(set, X509_ASN_ENCODING, list, &size) && !lstrcmpW(list, L"kernel32.dll") && !lstrcmpW(list + 13, L"last.dll") && !list[22]);
	CHECK(CryptGetDefaultOIDFunctionAddress(set, X509_ASN_ENCODING, list, 0, &function, &held) && function == (void *)GetProcAddress(kernel, KIND));
	CHECK(CryptFreeOIDFunctionAddress(held, 0));
	CHECK(CryptUnregisterDefaultOIDFunction(X509_ASN_ENCODING, KIND, L"kernel32.dll"));
	CHECK(!CryptUnregisterDefaultOIDFunction(X509_ASN_ENCODING, KIND, L"kernel32.dll") && GetLastError() == ERROR_FILE_NOT_FOUND);
	size = ARRAYSIZE(list);
	CHECK(CryptGetDefaultOIDDllList(set, X509_ASN_ENCODING, list, &size) && size == 10 && !lstrcmpW(list, L"last.dll"));
	CHECK(CryptUnregisterDefaultOIDFunction(X509_ASN_ENCODING, KIND, L"last.dll"));
}

static BOOL WINAPI counted(PCCRYPT_OID_INFO info, void *argument)
{
	CHECK(info->cbSize == sizeof *info && info->dwGroupId == CRYPT_ENHKEY_USAGE_OID_GROUP_ID);
	if (!lstrcmpA(info->pszOID, "1.2.3.4.5"))
		CHECK(!lstrcmpW(info->pwszName, L"Raven use"));
	else
		*(DWORD *)argument |= 1;
	if (!lstrcmpA(info->pszOID, "1.2.3.4.5"))
		*(DWORD *)argument |= 2;
	return TRUE;
}

static BOOL WINAPI stopped(PCCRYPT_OID_INFO info, void *argument)
{
	++*(DWORD *)argument;
	return FALSE;
}

/* Registered descriptions are read when the first one is looked for, so they come before every search. */
static void check_infos(void)
{
	CRYPT_OID_INFO use = {sizeof use, "1.2.3.4.5", L"Raven use", CRYPT_ENHKEY_USAGE_OID_GROUP_ID};
	const LPCWSTR signature[] = {L"SHA256", L"RSA"};
	PCCRYPT_OID_INFO found;
	DWORD seen = 0;

	CHECK(CryptRegisterOIDInfo(&use, 0));
	found = CryptFindOIDInfo(CRYPT_OID_INFO_OID_KEY, (void *)"1.2.3.4.5", 0);
	CHECK(found && !lstrcmpW(found->pwszName, L"Raven use") && found->dwGroupId == CRYPT_ENHKEY_USAGE_OID_GROUP_ID && !found->ExtraInfo.cbData);
	CHECK(CryptFindOIDInfo(CRYPT_OID_INFO_NAME_KEY, (void *)L"raven USE", CRYPT_ENHKEY_USAGE_OID_GROUP_ID) == found);
	CHECK(CryptEnumOIDInfo(CRYPT_ENHKEY_USAGE_OID_GROUP_ID, 0, &seen, counted) && seen == 3);
	seen = 0;
	CHECK(!CryptEnumOIDInfo(0, 0, &seen, stopped) && seen == 1);
	CHECK(CryptUnregisterOIDInfo(&use) && !CryptUnregisterOIDInfo(&use) && GetLastError() == ERROR_FILE_NOT_FOUND);
	found = CryptFindOIDInfo(CRYPT_OID_INFO_CNG_ALGID_KEY, (void *)L"AES", CRYPT_ENCRYPT_ALG_OID_GROUP_ID | 256 << CRYPT_OID_INFO_OID_GROUP_BIT_LEN_SHIFT);
	CHECK(found && !lstrcmpA(found->pszOID, szOID_NIST_AES256_CBC));
	found = CryptFindOIDInfo(CRYPT_OID_INFO_CNG_SIGN_KEY, (void *)signature, 0);
	CHECK(found && !lstrcmpA(found->pszOID, szOID_RSA_SHA256RSA));
}

int raven_entry(void)
{
	check_infos();
	check_installed();
	check_registered();
	return 0;
}
