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
