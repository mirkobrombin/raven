#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <appmodel.h>

#define FAMILY L"Raven.MsixTest_gh7ecn69rvjyc"
#ifdef _WIN64
#define ARCH L"x64"
#else
#define ARCH L"x86"
#endif
#define FULL_NAME L"Raven.MsixTest_1.2.3.4_" ARCH L"__gh7ecn69rvjyc"
#define FOLDER L"C:\\Program Files\\WindowsApps\\"

typedef LONG (WINAPI *package_name)(UINT32 *, PWSTR);
typedef LONG (WINAPI *package_id)(UINT32 *, BYTE *);

static BOOL same(package_name query, const WCHAR *expected)
{
	UINT32 length = 0;
	WCHAR text[MAX_PATH];
	if (!query || query(&length, NULL) != ERROR_INSUFFICIENT_BUFFER || length != lstrlenW(expected) + 1)
		return FALSE;
	return query(&length, text) == ERROR_SUCCESS && !lstrcmpW(text, expected);
}

/* GetCurrentPackageInfo: the package graph's head, the app's package, then the framework it depends on, each with its paths only when
 * full information is asked for; a buffer too small learns the size and count it needs. Answers whether a check failed. */
static BOOL package_graph(HMODULE kernel)
{
	LONG (WINAPI *info)(UINT32, UINT32 *, BYTE *, UINT32 *) = (void *)GetProcAddress(kernel, "GetCurrentPackageInfo");
	static union { PACKAGE_INFO entries[2]; BYTE bytes[4096]; } graph;
	UINT32 length = 8, count = 0;
	if (!info || info(PACKAGE_FILTER_HEAD | PACKAGE_FILTER_DIRECT | PACKAGE_INFORMATION_FULL, &length, graph.bytes, &count) !=
		ERROR_INSUFFICIENT_BUFFER || count != 2 || length <= 2 * sizeof(PACKAGE_INFO) || length > sizeof graph)
		return TRUE;
	if (info(PACKAGE_FILTER_HEAD | PACKAGE_FILTER_DIRECT | PACKAGE_INFORMATION_FULL, &length, graph.bytes, &count) != ERROR_SUCCESS ||
		count != 2)
		return TRUE;
	const PACKAGE_INFO *app = &graph.entries[0], *framework = &graph.entries[1];
	if (lstrcmpW(app->packageFullName, FULL_NAME) || lstrcmpW(app->packageFamilyName, FAMILY) || app->flags & PACKAGE_PROPERTY_FRAMEWORK ||
		lstrcmpW(app->path, FOLDER FULL_NAME) || lstrcmpW(app->packageId.name, L"Raven.MsixTest") || app->packageId.version.Major != 1 ||
		app->packageId.version.Revision != 4)
		return TRUE;
	if (lstrcmpW(framework->packageId.name, L"Raven.MsixFramework") || !(framework->flags & PACKAGE_PROPERTY_FRAMEWORK) ||
		framework->packageId.version.Minor != 7 || !framework->path || CompareStringOrdinal(framework->path, ARRAYSIZE(FOLDER) - 1, FOLDER,
		ARRAYSIZE(FOLDER) - 1, TRUE) != CSTR_EQUAL || lstrcmpW(framework->path + ARRAYSIZE(FOLDER) - 1, framework->packageFullName))
		return TRUE;
	/* The head alone, with basic information: no paths. */
	length = sizeof graph;
	return info(PACKAGE_FILTER_HEAD, &length, graph.bytes, &count) != ERROR_SUCCESS || count != 1 || app->path ||
		lstrcmpW(app->packageFullName, FULL_NAME);
}

int raven_entry(void)
{
	HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
	if (!kernel)
		return 1;
	if (!same((package_name)GetProcAddress(kernel, "GetCurrentPackageFullName"), FULL_NAME))
		return 2;
	if (!same((package_name)GetProcAddress(kernel, "GetCurrentPackageFamilyName"), FAMILY))
		return 3;
	if (!same((package_name)GetProcAddress(kernel, "GetCurrentApplicationUserModelId"), FAMILY L"!Main"))
		return 4;
	if (!same((package_name)GetProcAddress(kernel, "GetCurrentPackagePath"), FOLDER FULL_NAME))
		return 5;
	package_id query = (package_id)GetProcAddress(kernel, "GetCurrentPackageId");
	union { PACKAGE_ID id; BYTE bytes[512]; } result;
	UINT32 length = 0;
	if (!query || query(&length, NULL) != ERROR_INSUFFICIENT_BUFFER || length > sizeof(result) ||
		query(&length, result.bytes) != ERROR_SUCCESS || lstrcmpW(result.id.name, L"Raven.MsixTest") ||
		lstrcmpW(result.id.publisherId, L"gh7ecn69rvjyc"))
		return 6;
	HANDLE file = CreateFileW(L"C:\\Program Files\\WindowsApps\\" FULL_NAME L"\\app.exe", GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
	if (file != INVALID_HANDLE_VALUE || GetLastError() != ERROR_ACCESS_DENIED)
		return 7;
	/* The library of the framework package the app depends on is found through the package graph, after the app's own folder. */
	HMODULE framework = LoadLibraryW(L"raven-framework.dll");
	int (WINAPI *answer)(void) = framework ? (void *)GetProcAddress(framework, "framework_answer") : NULL;
	if (!answer || answer() != 42)
		return 8;
	return package_graph(kernel) ? 9 : 0;
}
