/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the shell says of a kind of file the program registers, the menu and the icon of a file of that kind, and a verb of its own, which
 * starts this same program on the file. */
#define COBJMACROS
#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shellapi.h>

#define CHECK(condition) do { ++checks; if (!(condition)) return __LINE__; } while (0)

static int checks;
static WCHAR self[MAX_PATH], document[MAX_PATH];
static const WCHAR started[] = L"RavenAssociationStarted";

static void set_text(const WCHAR *path, const WCHAR *name, const WCHAR *text)
{
	RegSetKeyValueW(HKEY_CURRENT_USER, path, name, REG_SZ, text, (lstrlenW(text) + 1) * sizeof(WCHAR));
}

static void register_kind(void)
{
	WCHAR command[2 * MAX_PATH];
	set_text(L"Software\\Classes\\.rvntest", NULL, L"Raven.Test");
	set_text(L"Software\\Classes\\.rvntest", L"Content Type", L"text/x-raven");
	set_text(L"Software\\Classes\\Raven.Test", NULL, L"Raven document");
	set_text(L"Software\\Classes\\Raven.Test\\DefaultIcon", NULL, L"C:\\icons.dll,3");
	wsprintfW(command, L"\"%s\" \"%%1\"", self);
	set_text(L"Software\\Classes\\Raven.Test\\shell\\open\\command", NULL, command);
	wsprintfW(command, L"\"%s\" marked \"%%1\"", self);
	set_text(L"Software\\Classes\\Raven.Test\\shell\\mark\\command", NULL, command);
}

static int check_strings(void)
{
	WCHAR text[2 * MAX_PATH];
	DWORD size = ARRAYSIZE(text), needed = 0;
	PERCEIVED kind;
	PERCEIVEDFLAG flags;
	IQueryAssociations *about;
	HKEY key;
	CHECK(AssocQueryStringW(0, ASSOCSTR_EXECUTABLE, L".rvntest", NULL, text, &size) == S_OK && !lstrcmpiW(text, self));
	size = ARRAYSIZE(text);
	CHECK(AssocQueryStringW(0, ASSOCSTR_FRIENDLYDOCNAME, L".rvntest", NULL, text, &size) == S_OK && !lstrcmpW(text, L"Raven document"));
	size = ARRAYSIZE(text);
	CHECK(AssocQueryStringW(0, ASSOCSTR_CONTENTTYPE, L".rvntest", NULL, text, &size) == S_OK && !lstrcmpW(text, L"text/x-raven"));
	CHECK(AssocQueryStringW(0, ASSOCSTR_FRIENDLYDOCNAME, L".rvntest", NULL, NULL, &needed) == S_FALSE && needed == 15);
	size = ARRAYSIZE(text);
	CHECK(FAILED(AssocQueryStringW(0, ASSOCSTR_EXECUTABLE, L".rvnnone", NULL, text, &size)));
	CHECK(AssocQueryKeyW(0, ASSOCKEY_CLASS, L".rvntest", NULL, &key) == S_OK);
	size = sizeof text;
	CHECK(!RegQueryValueExW(key, NULL, NULL, NULL, (BYTE *)text, &size) && !lstrcmpW(text, L"Raven document"));
	RegCloseKey(key);
	CHECK(AssocCreate(CLSID_QueryAssociations, &IID_IQueryAssociations, (void **)&about) == S_OK);
	size = ARRAYSIZE(text);
	CHECK(about->lpVtbl->Init(about, 0, L"Raven.Test", NULL, NULL) == S_OK &&
		about->lpVtbl->GetString(about, 0, ASSOCSTR_DEFAULTICON, NULL, text, &size) == S_OK && !lstrcmpiW(text, L"C:\\icons.dll,3"));
	about->lpVtbl->Release(about);
	CHECK(AssocGetPerceivedType(L".txt", &kind, &flags, NULL) == S_OK && kind == PERCEIVED_TYPE_TEXT);
	CHECK(AssocIsDangerous(L".exe") && !AssocIsDangerous(L".txt"));
	return 0;
}

static int check_menu(void)
{
	IShellItem *item;
	IContextMenu *menu;
	IExtractIconW *icon;
	WCHAR text[MAX_PATH];
	char verb[64];
	UINT flags;
	int index, number = -1, mark = 0;
	const HMENU popup = CreatePopupMenu();
	CHECK(SHCreateItemFromParsingName(document, NULL, &IID_IShellItem, (void **)&item) == S_OK);
	CHECK(IShellItem_BindToHandler(item, NULL, &BHID_SFUIObject, &IID_IContextMenu, (void **)&menu) == S_OK);
	const HRESULT added = IContextMenu_QueryContextMenu(menu, popup, 0, 100, 200, CMF_NORMAL);
	CHECK(SUCCEEDED(added) && HRESULT_CODE(added) >= 2);
	for (index = 0; index < HRESULT_CODE(added); ++index)
		if (IContextMenu_GetCommandString(menu, index, GCS_VERBA, NULL, verb, sizeof verb) == S_OK && !lstrcmpiA(verb, "mark"))
			mark = 1;
	CHECK(mark && GetMenuDefaultItem(popup, FALSE, 0) != (UINT)-1);
	IContextMenu_Release(menu);
	CHECK(IShellItem_BindToHandler(item, NULL, &BHID_SFUIObject, &IID_IExtractIconW, (void **)&icon) == S_OK);
	CHECK(((HRESULT (WINAPI *)(void *, UINT, PWSTR, UINT, int *, UINT *))(*(void ***)icon)[3])(icon, 0, text, MAX_PATH, &number, &flags) == S_OK && !lstrcmpiW(text, L"C:\\icons.dll") && number == 3);
	IUnknown_Release((IUnknown *)icon);
	IShellItem_Release(item);
	DestroyMenu(popup);
	return 0;
}

static int check_verb(void)
{
	const HANDLE event = CreateEventW(NULL, TRUE, FALSE, started);
	SHELLEXECUTEINFOW about = {sizeof about, SEE_MASK_FLAG_NO_UI};
	about.lpVerb = L"mark";
	about.lpFile = document;
	about.nShow = SW_SHOWNORMAL;
	CHECK(event && ShellExecuteExW(&about));
	CHECK(WaitForSingleObject(event, 20000) == WAIT_OBJECT_0);
	about.lpVerb = L"no-such-verb";
	CHECK(!ShellExecuteExW(&about) && GetLastError() == ERROR_NO_ASSOCIATION);
	CloseHandle(event);
	return 0;
}

void raven_entry(void)
{
	static int (*const parts[])(void) = {check_strings, check_menu, check_verb};
	static const char *const names[] = {"associations", "menu", "verb"};
	const HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
	char line[128];
	DWORD done;
	int failures = 0;
	if (StrStrW(GetCommandLineW(), L" marked ")) {
		SetEvent(OpenEventW(EVENT_MODIFY_STATE, FALSE, started));
		ExitProcess(0);
	}
	CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
	GetModuleFileNameW(NULL, self, MAX_PATH);
	GetTempPathW(MAX_PATH, document);
	lstrcatW(document, L"association.rvntest");
	CloseHandle(CreateFileW(document, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));
	register_kind();
	for (int index = 0; index < (int)ARRAYSIZE(parts); ++index) {
		const int failed = parts[index]();
		if (failed)
			WriteFile(output, line, wsprintfA(line, "FAIL %s, line %d, error %lu\r\n", names[index], failed, GetLastError()), &done, NULL);
		failures += failed != 0;
	}
	DeleteFileW(document);
	if (!failures)
		WriteFile(output, line, wsprintfA(line, "%d checks passed\r\n", checks), &done, NULL);
	ExitProcess(failures);
}
