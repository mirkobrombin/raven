#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <msi.h>

/* A package whose DLL custom actions run in the installer's custom action server: the immediate one reads a package property and
   records it in the registry, directly and through a temporary row of the package's Registry table; the deferred one, on request,
   fails the installation, and the installer rolls back the file it had put in place, runs the rollback action and leaves the product
   unregistered. A commit action runs only after the installation that succeeds. */

/* An action library of the other width writes through that width's view of the registry, as a 32-bit one does on 64-bit Windows. */
#ifndef ACTION_VIEW
#define ACTION_VIEW 0
#endif

static const WCHAR product[] = L"{3F6A2B1C-8D4E-4A7B-9C1D-2E3F4A5B6C7D}";
static const WCHAR component[] = L"{6B5A4C3D-2E1F-4A0B-9C8D-7E6F5A4B3C2D}";
static const WCHAR narrow_component[] = L"{1D2C3B4A-5F6E-4B7A-8D9C-0A1B2C3D4E5F}";

static BOOL same(const WCHAR *a, const WCHAR *b)
{
	while (*a && *a == *b)
		++a, ++b;
	return *a == *b;
}

static BOOL marked(const WCHAR *name)
{
	HKEY key;
	BOOL found = FALSE;
	if (!RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\RavenSample", 0, KEY_READ | ACTION_VIEW, &key)) {
		found = !RegQueryValueExW(key, name, NULL, NULL, NULL, NULL);
		RegCloseKey(key);
	}
	return found;
}

static void remove_marker(void)
{
	HKEY key;
	if (!RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\RavenSample", 0, KEY_SET_VALUE | ACTION_VIEW, &key)) {
		RegDeleteValueW(key, L"FromCustomAction");
		RegDeleteValueW(key, L"FromRollback");
		RegDeleteValueW(key, L"FromCommit");
		RegCloseKey(key);
	}
	if (!RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\RavenSample", 0, KEY_SET_VALUE, &key)) {
		RegDeleteValueW(key, L"FromTemporaryRow");
		RegCloseKey(key);
	}
}

static const WCHAR undo_key[] = L"Software\\RavenUndo", narrow_key[] = L"Software\\RavenUndoNarrow";

static BOOL put(const WCHAR *path, const WCHAR *name, const WCHAR *text, REGSAM view)
{
	HKEY key;
	if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, 0, KEY_WRITE | view, NULL, &key, NULL))
		return FALSE;
	const LSTATUS status = text ? RegSetValueExW(key, name, 0, REG_SZ, (const BYTE *)text, (lstrlenW(text) + 1) * sizeof(WCHAR)) : 0;
	RegCloseKey(key);
	return !status;
}

/* Whether a key is there, and holds the text in a value or, without a text, no such value. */
static BOOL holds(const WCHAR *path, const WCHAR *name, const WCHAR *text, REGSAM view)
{
	HKEY key;
	WCHAR value[64];
	DWORD size = sizeof value;
	if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_READ | view, &key))
		return FALSE;
	const LSTATUS status = RegQueryValueExW(key, name, NULL, NULL, (BYTE *)value, &size);
	RegCloseKey(key);
	return text ? !status && same(value, text) : status == ERROR_FILE_NOT_FOUND;
}

static BOOL there(const WCHAR *path, REGSAM view)
{
	HKEY key;
	if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_READ | view, &key))
		return FALSE;
	RegCloseKey(key);
	return TRUE;
}

int raven_entry(void)
{
	WCHAR package[MAX_PATH], path[MAX_PATH], value[64];
	unsigned cut = GetModuleFileNameW(NULL, package, MAX_PATH);
	while (cut && package[cut - 1] != L'\\')
		--cut;
	const WCHAR name[] = L"custom.msi";
	for (unsigned i = 0; name[i]; ++i)
		package[cut++] = name[i];
	package[cut] = 0;
	MsiSetInternalUI(INSTALLUILEVEL_NONE, NULL);
	if (MsiQueryProductStateW(product) == INSTALLSTATE_DEFAULT)
		MsiConfigureProductW(product, INSTALLLEVEL_DEFAULT, INSTALLSTATE_ABSENT);
	remove_marker();

	UINT result = MsiInstallProductW(package, L"CA_VALUE=from-the-command-line");
	if (result != ERROR_SUCCESS)
		return 100 + (int)(result % 100);
	HKEY key;
	DWORD size = sizeof value, type = 0;
	if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\RavenSample", 0, KEY_READ | ACTION_VIEW, &key) ||
		RegQueryValueExW(key, L"FromCustomAction", NULL, &type, (BYTE *)value, &size) || type != REG_SZ || !same(value, L"from-the-command-line"))
		return 2;
	RegCloseKey(key);
	/* The package's registry rows, the temporary one included, go to the view of the package's own width. */
	size = sizeof value;
	if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"Software\\RavenSample", 0, KEY_READ, &key) ||
		RegQueryValueExW(key, L"FromTemporaryRow", NULL, &type, (BYTE *)value, &size) || type != REG_SZ || !same(value, L"from-the-command-line"))
		return 6;
	RegCloseKey(key);
	/* The installation succeeded: its commit action ran, its rollback action did not. */
	if (!marked(L"FromCommit") || marked(L"FromRollback"))
		return 7;
	size = MAX_PATH;
	if (MsiGetComponentPathW(product, component, path, &size) != INSTALLSTATE_LOCAL)
		return 3;
	/* A component known by a registry value: its path is the number of the root, the key and the name. */
	WCHAR registry_path[MAX_PATH];
	size = MAX_PATH;
	if (MsiGetComponentPathW(product, narrow_component, registry_path, &size) != INSTALLSTATE_LOCAL ||
		!same(registry_path, L"02:\\Software\\RavenUndoNarrow\\Value"))
		return 14;
	if (MsiConfigureProductW(product, INSTALLLEVEL_DEFAULT, INSTALLSTATE_ABSENT) != ERROR_SUCCESS || MsiQueryProductStateW(product) != INSTALLSTATE_UNKNOWN)
		return 4;
	remove_marker();
	if (there(L"Software\\RavenUndo\\Made\\Below", 0) || there(narrow_key, KEY_WOW64_32KEY))
		return 9;
	RegDeleteTreeW(HKEY_LOCAL_MACHINE, undo_key);
	if (!put(L"Software\\RavenUndo\\Kept", NULL, L"old", 0) || !put(L"Software\\RavenUndo\\Empty", NULL, NULL, 0) ||
		!put(narrow_key, L"Value", L"old", KEY_WOW64_32KEY))
		return 10;

	/* The deferred action fails after the file and the registry were written: the whole installation is undone, and nothing else is. */
	result = MsiInstallProductW(package, L"FAIL=1");
	if (result != ERROR_INSTALL_FAILURE)
		return 200 + (int)(result % 100);
	if (MsiQueryProductStateW(product) != INSTALLSTATE_UNKNOWN || GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES)
		return 5;
	if (!marked(L"FromRollback") || marked(L"FromCommit"))
		return 8;
	if (!holds(L"Software\\RavenUndo\\Kept", NULL, L"old", 0) || !holds(L"Software\\RavenUndo\\Empty", L"Value", NULL, 0))
		return 11;
	if (there(L"Software\\RavenUndo\\Made", 0))
		return 12;
	/* A component of 32 bits is undone in the view it was written to. */
	if (!holds(narrow_key, L"Value", L"old", KEY_WOW64_32KEY) || (sizeof(void *) == 8 && there(narrow_key, 0)))
		return 13;
	RegDeleteTreeW(HKEY_LOCAL_MACHINE, undo_key);
	RegDeleteKeyExW(HKEY_LOCAL_MACHINE, narrow_key, KEY_WOW64_32KEY, 0);
	return 0;
}
