#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <icm.h>

// GetColorDirectory answers this machine's colour profile folder, after telling a caller the size it needs.

#define CHECK(code, condition) do { if (!(condition)) return code; } while (0)

static int same(const WCHAR *left, const WCHAR *right)
{
	unsigned i = 0;
	for (; right[i]; ++i) if (left[i] != right[i]) return 0;
	return !left[i];
}

static int ends_with(const WCHAR *text, const WCHAR *end)
{
	unsigned length = 0, tail = 0;
	while (text[length]) ++length;
	while (end[tail]) ++tail;
	return length >= tail && same(text + length - tail, end);
}

int raven_entry(void)
{
	DWORD size = 0;
	WCHAR color[MAX_PATH];
	SetLastError(0);
	CHECK(1, !GetColorDirectoryW(0, 0, &size) && GetLastError() == ERROR_INSUFFICIENT_BUFFER && size > 2 && size <= sizeof(color));
	CHECK(2, GetColorDirectoryW(0, color, &size) && ends_with(color, L"\\spool\\drivers\\color"));
	SetLastError(0);
	CHECK(3, !GetColorDirectoryW(0, color, 0) && GetLastError() == ERROR_INVALID_PARAMETER);
	char narrow[MAX_PATH];
	size = sizeof(narrow);
	CHECK(4, GetColorDirectoryA(0, narrow, &size) && narrow[0] == 'C' && narrow[1] == ':');
	/* What Affinity asks: whose profiles a screen takes, the default one, and the list of those for screens. */
	const HMODULE library = LoadLibraryW(L"mscms.dll");
	BOOL (WINAPI *const own_profiles)(const WCHAR *, DWORD, BOOL *) = (void *)GetProcAddress(library, "WcsGetUsePerUserProfiles");
	BOOL (WINAPI *const default_size)(int, const WCHAR *, int, int, DWORD, DWORD *) = (void *)GetProcAddress(library, "WcsGetDefaultColorProfileSize");
	BOOL (WINAPI *const default_name)(int, const WCHAR *, int, int, DWORD, DWORD, WCHAR *) = (void *)GetProcAddress(library, "WcsGetDefaultColorProfile");
	BOOL (WINAPI *const list_size)(int, ENUMTYPEW *, DWORD *) = (void *)GetProcAddress(library, "WcsEnumColorProfilesSize");
	BOOL (WINAPI *const list)(int, ENUMTYPEW *, BYTE *, DWORD, DWORD *) = (void *)GetProcAddress(library, "WcsEnumColorProfiles");
	CHECK(5, own_profiles && default_size && default_name && list_size && list);
	BOOL own = TRUE;
	CHECK(6, own_profiles(L"\\\\.\\DISPLAY1", 0x6d6e7472, &own) && !own);
	CHECK(7, !own_profiles(L"\\\\.\\DISPLAY1", 1, &own) && GetLastError() == ERROR_INVALID_PARAMETER);
	size = 0;
	CHECK(8, default_size(0, 0, 0, 4, 0, &size) && size > 2 && size <= sizeof(color));
	CHECK(9, default_name(0, 0, 0, 4, 0, size, color) && ends_with(color, L".icm") && !color[size / 2 - 1]);
	CHECK(10, !default_name(0, 0, 0, 4, 0, size - 2, color) && GetLastError() == ERROR_INSUFFICIENT_BUFFER);
	static ENUMTYPEW wanted;
	static BYTE names[4096];
	DWORD count = 0;
	wanted.dwSize = sizeof wanted;
	wanted.dwVersion = ENUM_TYPE_VERSION;
	wanted.dwFields = ET_DEVICECLASS;
	wanted.dwDeviceClass = 0x6d6e7472;
	CHECK(11, list_size(0, &wanted, &size) && size > 2 && size <= sizeof names && list(0, &wanted, names, size, &count) && count);
	CHECK(12, !names[size - 1] && !names[size - 2] && !names[size - 3] && !names[size - 4]);
	BOOL (WINAPI *const intent_of)(int, DWORD *) = (void *)GetProcAddress(library, "WcsGetDefaultRenderingIntent");
	HPROFILE (WINAPI *const open)(PROFILE *, PROFILE *, PROFILE *, DWORD, DWORD, DWORD, DWORD) = (void *)GetProcAddress(library, "WcsOpenColorProfileW");
	DWORD intent = 99;
	CHECK(13, intent_of && open && intent_of(1, &intent) && intent == INTENT_PERCEPTUAL && !intent_of(2, &intent));
	/* The default profile, by its bare name, is an ICC one that opens. */
	size = sizeof color;
	CHECK(14, default_name(0, 0, 0, 4, 0, size, color));
	PROFILE standard = {PROFILE_FILENAME, color, (lstrlenW(color) + 1) * sizeof *color};
	const HPROFILE opened = open(&standard, 0, 0, PROFILE_READ, FILE_SHARE_READ, OPEN_EXISTING, 0);
	BOOL valid = FALSE;
	CHECK(15, opened && IsColorProfileValid(opened, &valid) && valid && CloseColorProfile(opened));
	return 0;
}
