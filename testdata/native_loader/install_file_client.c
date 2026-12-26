/* What installers ask of the system: where a file belongs and putting it there without losing a newer one, the restriction policies, a
 * registry file of their own, trustees and the event log. The exit code is the line of the first check that failed. */
#include <windows.h>
#include <aclapi.h>
#include <psapi.h>
#include <winsafer.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

static WCHAR root[MAX_PATH], one[MAX_PATH], two[MAX_PATH], old[MAX_PATH];

static void join(WCHAR *path, const WCHAR *folder, const WCHAR *name)
{
	wsprintfW(path, L"%s\\%s", folder, name);
}

static BOOL put(const WCHAR *folder, const WCHAR *name, const char *text)
{
	WCHAR path[MAX_PATH];
	DWORD written = 0;
	join(path, folder, name);
	const HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	const BOOL done = WriteFile(file, text, (DWORD)lstrlenA(text), &written, NULL);
	return CloseHandle(file) && done;
}

static BOOL present(const WCHAR *folder, const WCHAR *name)
{
	WCHAR path[MAX_PATH];
	join(path, folder, name);
	return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

static BOOL is(const WCHAR *left, const WCHAR *right)
{
	return !lstrcmpiW(left, right);
}

/* A copy of this program with a version resource that holds nothing but its numbers. */
static BOOL versioned(const WCHAR *folder, const WCHAR *name, WORD major)
{
	struct {
		WORD length, value_length, type;
		WCHAR key[16];
		WORD padding;
		VS_FIXEDFILEINFO info;
	} block = {sizeof block, sizeof block.info, 0, L"VS_VERSION_INFO", 0,
		{VS_FFI_SIGNATURE, VS_FFI_STRUCVERSION, 0, 0, 0, 0, VS_FFI_FILEFLAGSMASK, 0, VOS_NT_WINDOWS32, VFT_DLL, 0, 0, 0}};
	WCHAR own[MAX_PATH], path[MAX_PATH];
	block.info.dwFileVersionMS = block.info.dwProductVersionMS = MAKELONG(0, major);
	join(path, folder, name);
	if (!GetModuleFileNameW(NULL, own, MAX_PATH) || !CopyFileW(own, path, FALSE))
		return FALSE;
	const HANDLE update = BeginUpdateResourceW(path, FALSE);
	return update && UpdateResourceW(update, (LPCWSTR)RT_VERSION, MAKEINTRESOURCEW(1), 1033, &block, sizeof block) && EndUpdateResourceW(update, FALSE);
}

static int find(void)
{
	WCHAR current[MAX_PATH], wanted[MAX_PATH], system[MAX_PATH];
	char narrow_folder[MAX_PATH], narrow[MAX_PATH], narrow_wanted[MAX_PATH];
	UINT size = MAX_PATH, wanted_size = MAX_PATH;
	WCHAR name[] = L"x.txt", missing[] = L"none.txt";
	GetSystemDirectoryW(system, MAX_PATH);
	CHECK(VerFindFileW(0, name, NULL, one, current, &size, wanted, &wanted_size) == 0);
	CHECK(is(current, one) && is(wanted, one) && size == (UINT)lstrlenW(one) + 1 && wanted_size == size);
	size = wanted_size = MAX_PATH;
	CHECK(VerFindFileW(0, missing, NULL, two, current, &size, wanted, &wanted_size) == VFF_CURNEDEST);
	CHECK(!current[0] && size == 1 && is(wanted, two));
	size = wanted_size = MAX_PATH;
	CHECK(VerFindFileW(VFFF_ISSHAREDFILE, name, NULL, one, current, &size, wanted, &wanted_size) == VFF_CURNEDEST);
	CHECK(is(current, one) && is(wanted, system));
	size = 2;
	wanted_size = MAX_PATH;
	CHECK(VerFindFileW(0, name, NULL, one, current, &size, wanted, &wanted_size) & VFF_BUFFTOOSMALL);
	CHECK(size == (UINT)lstrlenW(one) + 1);
	size = wanted_size = MAX_PATH;
	WideCharToMultiByte(CP_ACP, 0, one, -1, narrow_folder, MAX_PATH, NULL, NULL);
	CHECK(VerFindFileA(0, (char *)"x.txt", NULL, narrow_folder, narrow, &size, narrow_wanted, &wanted_size) == 0);
	CHECK(!lstrcmpiA(narrow, narrow_folder) && !lstrcmpiA(narrow_wanted, narrow_folder));
	return 0;
}

static DWORD install(DWORD flags, const WCHAR *source, const WCHAR *name, const WCHAR *from, const WCHAR *to, const WCHAR *current, WCHAR *temporary)
{
	UINT size = MAX_PATH;
	temporary[0] = 0;
	return VerInstallFileW(flags, (WCHAR *)source, (WCHAR *)name, (WCHAR *)from, (WCHAR *)to, (WCHAR *)current, temporary, &size);
}

static int put_in_place(void)
{
	WCHAR temporary[MAX_PATH], path[MAX_PATH], nowhere[MAX_PATH];
	join(nowhere, root, L"nowhere");
	CHECK(install(0, L"x.txt", L"y.txt", one, two, L"", temporary) == 0 && present(two, L"y.txt") && !temporary[0]);
	CHECK(install(0, L"none.txt", L"y.txt", one, two, two, temporary) == VIF_CANNOTREADSRC);
	CHECK(install(0, L"x.txt", L"y.txt", one, nowhere, two, temporary) == VIF_CANNOTCREATE);
	/* The earlier copy goes, unless the program wants it kept. */
	CHECK(put(old, L"y.txt", "old") && install(VIFF_DONTDELETEOLD, L"x.txt", L"y.txt", one, two, old, temporary) == 0 && present(old, L"y.txt"));
	CHECK(install(0, L"x.txt", L"y.txt", one, two, old, temporary) == 0 && !present(old, L"y.txt"));
	join(path, two, L"y.txt");
	CHECK(SetFileAttributesW(path, FILE_ATTRIBUTE_READONLY));
	CHECK(install(0, L"x.txt", L"y.txt", one, two, two, temporary) == VIF_WRITEPROT);
	CHECK(SetFileAttributesW(path, FILE_ATTRIBUTE_NORMAL));
	/* A newer file stays, with the older one beside it under the name of a temporary file. */
	CHECK(versioned(one, L"new.dll", 2) && versioned(one, L"old.dll", 1));
	CHECK(install(0, L"new.dll", L"k.dll", one, two, two, temporary) == 0);
	CHECK(install(0, L"old.dll", L"k.dll", one, two, two, temporary) == (VIF_TEMPFILE | VIF_MISMATCH | VIF_SRCOLD));
	CHECK(temporary[0] && present(two, temporary));
	CHECK(install(0, L"new.dll", L"k.dll", one, two, two, temporary) == 0);
	CHECK(install(0, L"x.txt", L"k.dll", one, two, two, temporary) == (VIF_TEMPFILE | VIF_MISMATCH | VIF_SRCOLD));
	CHECK(install(VIFF_FORCEINSTALL, L"old.dll", L"k.dll", one, two, two, temporary) == 0);
	return 0;
}

static int policies(void)
{
	static WCHAR program[] = L"C:\\Windows\\System32\\notepad.exe";
	SAFER_CODE_PROPERTIES code = {.cbSize = sizeof code, .dwCheckFlags = SAFER_CRITERIA_IMAGEPATH, .ImagePath = program};
	SAFER_LEVEL_HANDLE level = NULL;
	HANDLE token = NULL;
	DWORD id = 0, needed = 0, levels[8];
	CHECK(SaferCreateLevel(SAFER_SCOPEID_USER, SAFER_LEVELID_NORMALUSER, SAFER_LEVEL_OPEN, &level, NULL) && level);
	CHECK(SaferGetLevelInformation(level, SaferObjectLevelId, &id, sizeof id, &needed) && id == SAFER_LEVELID_NORMALUSER && needed == 4);
	CHECK(SaferComputeTokenFromLevel(level, NULL, &token, 0, NULL) && token && CloseHandle(token) && SaferCloseLevel(level));
	CHECK(!SaferCreateLevel(3, SAFER_LEVELID_NORMALUSER, SAFER_LEVEL_OPEN, &level, NULL) && GetLastError() == ERROR_INVALID_PARAMETER);
	CHECK(!SaferCreateLevel(SAFER_SCOPEID_MACHINE, 77, SAFER_LEVEL_OPEN, &level, NULL) && GetLastError() == ERROR_NOT_FOUND);
	CHECK(SaferGetPolicyInformation(SAFER_SCOPEID_MACHINE, SaferPolicyLevelList, sizeof levels, levels, &needed, NULL) && needed == 12 && !levels[0]);
	CHECK(SaferGetPolicyInformation(SAFER_SCOPEID_MACHINE, SaferPolicyDefaultLevel, sizeof id, &id, &needed, NULL) && id == SAFER_LEVELID_FULLYTRUSTED);
	CHECK(SaferIdentifyLevel(1, &code, &level, NULL));
	CHECK(SaferGetLevelInformation(level, SaferObjectLevelId, &id, sizeof id, &needed) && id == SAFER_LEVELID_FULLYTRUSTED);
	token = level;
	CHECK(SaferComputeTokenFromLevel(level, NULL, &token, SAFER_TOKEN_NULL_IF_EQUAL, NULL) && !token && SaferCloseLevel(level));
	CHECK(SaferiIsExecutableFileType(L"a.msi", FALSE) && !SaferiIsExecutableFileType(L"a.txt", FALSE) && !SaferiIsExecutableFileType(L"a.exe", TRUE));
	return 0;
}

static int the_rest(void)
{
	WCHAR name[] = L"Everyone";
	TRUSTEEW trustee;
	DWORD count = 99;
	BOOL off = FALSE;
	void *driver;
	BuildTrusteeWithNameW(&trustee, name);
	CHECK(trustee.TrusteeForm == TRUSTEE_IS_NAME && trustee.TrusteeType == TRUSTEE_IS_UNKNOWN && trustee.ptstrName == name);
	CHECK(GetTrusteeFormW(&trustee) == TRUSTEE_IS_NAME && GetTrusteeTypeW(&trustee) == TRUSTEE_IS_UNKNOWN && GetTrusteeNameW(&trustee) == name);
	CHECK(RegQueryReflectionKey(HKEY_LOCAL_MACHINE, &off) == ERROR_SUCCESS && off && RegDisableReflectionKey(HKEY_LOCAL_MACHINE) == ERROR_SUCCESS);
	const HANDLE log = OpenEventLogW(NULL, L"Application");
	CHECK(log && GetNumberOfEventLogRecords(log, &count) && count != 99 && GetOldestEventLogRecord(log, &count) && CloseEventLog(log));
	CHECK(EmptyWorkingSet(GetCurrentProcess()) && EnumDeviceDrivers(&driver, sizeof driver, &count));
	return 0;
}

int raven_entry(void)
{
	GetTempPathW(MAX_PATH, one);
	GetTempFileNameW(one, L"ver", 0, root);
	DeleteFileW(root);
	join(one, root, L"one");
	join(two, root, L"two");
	join(old, root, L"old");
	int line = CreateDirectoryW(root, NULL) && CreateDirectoryW(one, NULL) && CreateDirectoryW(two, NULL) && CreateDirectoryW(old, NULL) &&
		put(one, L"x.txt", "one") ? 0 : __LINE__;
	if (!line)
		line = find();
	if (!line)
		line = put_in_place();
	if (!line)
		line = policies();
	if (!line)
		line = the_rest();
	ExitProcess((UINT)line);
}
