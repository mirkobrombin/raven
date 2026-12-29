#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* Programs of each width have a CLSID and an Interface key of their own, whichever way they come to them; the other classes are the
   same for both. */

static const WCHAR one[] = L"CLSID\\{7c0b8a51-2f4d-4c1e-8a93-1d5e6f708192}";
static const REGSAM own = sizeof(void *) == 8 ? KEY_WOW64_64KEY : KEY_WOW64_32KEY, other = sizeof(void *) == 8 ? KEY_WOW64_32KEY : KEY_WOW64_64KEY;

static BOOL write_text(HKEY root, REGSAM view, const WCHAR *path, const WCHAR *text)
{
	HKEY key;
	if (RegCreateKeyExW(root, path, 0, NULL, 0, KEY_WRITE | view, NULL, &key, NULL))
		return FALSE;
	const LSTATUS status = RegSetValueExW(key, NULL, 0, REG_SZ, (const BYTE *)text, (DWORD)(lstrlenW(text) + 1) * sizeof(WCHAR));
	RegCloseKey(key);
	return status == ERROR_SUCCESS;
}

/* Whether the key's unnamed value is this text; NULL asks for no such key. */
static BOOL reads(HKEY root, REGSAM view, const WCHAR *path, const WCHAR *expected)
{
	WCHAR text[64];
	DWORD size = sizeof text;
	HKEY key;
	LSTATUS status = RegOpenKeyExW(root, path, 0, KEY_READ | view, &key);
	if (status)
		return !expected && status == ERROR_FILE_NOT_FOUND;
	status = RegQueryValueExW(key, NULL, NULL, NULL, (BYTE *)text, &size);
	RegCloseKey(key);
	return expected && !status && !lstrcmpW(text, expected);
}

static int views(void)
{
	static WCHAR path[96] = L"Wow6432Node\\";
	HKEY key;
	lstrcatW(path, one);
	RegDeleteKeyExW(HKEY_CLASSES_ROOT, one, own, 0);
	RegDeleteKeyExW(HKEY_CLASSES_ROOT, one, other, 0);
	if (!write_text(HKEY_CLASSES_ROOT, 0, one, L"own"))
		return 10;
	if (!reads(HKEY_CLASSES_ROOT, own, one, L"own") || !reads(HKEY_CLASSES_ROOT, other, one, NULL))
		return 11;
	if (!write_text(HKEY_CLASSES_ROOT, other, one, L"other") || !reads(HKEY_CLASSES_ROOT, 0, one, L"own") || !reads(HKEY_CLASSES_ROOT, other, one, L"other"))
		return 12;
	if (!reads(HKEY_CLASSES_ROOT, 0, path, sizeof(void *) == 8 ? L"other" : L"own"))
		return 13;
	/* Through the classes of the machine, opened first or named whole, and through the software key. */
	if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\Classes", 0, KEY_READ, &key))
		return 14;
	if (!reads(key, 0, one, L"own") || RegCloseKey(key))
		return 15;
	lstrcpyW(path, L"Software\\Classes\\");
	lstrcatW(path, one);
	if (!reads(HKEY_LOCAL_MACHINE, 0, path, L"own") || !reads(HKEY_LOCAL_MACHINE, other, path, L"other"))
		return 16;
	if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software", 0, KEY_READ, &key))
		return 17;
	if (!reads(key, 0, path + 9, L"own") || RegCloseKey(key))
		return 18;
	if (RegOpenKeyExW(HKEY_CLASSES_ROOT, L"CLSID", 0, KEY_READ, &key))
		return 19;
	if (!reads(key, 0, one + 6, L"own") || RegCloseKey(key))
		return 20;
	if (RegDeleteKeyExW(HKEY_CLASSES_ROOT, one, other, 0) || !reads(HKEY_CLASSES_ROOT, other, one, NULL) || !reads(HKEY_CLASSES_ROOT, 0, one, L"own"))
		return 21;
	if (RegDeleteKeyW(HKEY_CLASSES_ROOT, one) || !reads(HKEY_CLASSES_ROOT, 0, one, NULL))
		return 22;
	if (!write_text(HKEY_CLASSES_ROOT, 0, L"RavenClassViewTest", L"both") || !reads(HKEY_CLASSES_ROOT, other, L"RavenClassViewTest", L"both") ||
		RegDeleteKeyW(HKEY_CLASSES_ROOT, L"RavenClassViewTest"))
		return 23;
	return 0;
}

int raven_entry(void)
{
	return views();
}
