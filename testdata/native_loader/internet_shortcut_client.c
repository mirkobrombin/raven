/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Internet shortcuts: an address set, guessed and refused, the file they are kept in, written here and by hand, and their properties. */
#define COBJMACROS
#include <initguid.h>
#include <windows.h>
#include <shlobj.h>
#include <intshcut.h>
#include <isguids.h>
#include <shlguid.h>

#define CHECK(condition) do { ++checks; if (!(condition)) return __LINE__; } while (0)

static int checks;

static int run(void)
{
	static const char written[] = "[InternetShortcut]\r\nURL=https://example.org/page?a=1\r\nIconFile=C:\\some.ico\r\nIconIndex=3\r\nHotKey=0\r\n";
	const PROPSPEC wanted[] = {{PRSPEC_PROPID, {PID_IS_URL}}, {PRSPEC_PROPID, {PID_IS_ICONINDEX}}};
	WCHAR folder[MAX_PATH], path[MAX_PATH], text[256], *address = NULL, *name = NULL;
	IUniformResourceLocatorW *link, *again;
	IUniformResourceLocatorA *narrow;
	IPropertySetStorage *sets;
	IPropertyStorage *set;
	PROPVARIANT values[2];
	IPersistFile *file;
	char *said = NULL;
	CLSID clsid;
	HANDLE handle;
	DWORD size;
	CoInitialize(NULL);
	CHECK(!CLSIDFromProgID(L"InternetShortcut", &clsid) && IsEqualGUID(&clsid, &CLSID_InternetShortcut));
	CHECK(!CoCreateInstance(&CLSID_InternetShortcut, NULL, CLSCTX_INPROC_SERVER, &IID_IUniformResourceLocatorW, (void **)&link));
	CHECK(link->lpVtbl->GetURL(link, &address) == S_FALSE && !address);
	CHECK(!link->lpVtbl->SetURL(link, L"http://example.org/", 0) && !link->lpVtbl->GetURL(link, &address));
	CHECK(!lstrcmpW(address, L"http://example.org/"));
	CoTaskMemFree(address);
	CHECK(FAILED(link->lpVtbl->SetURL(link, L"www.example.org", 0)));
	CHECK(!link->lpVtbl->SetURL(link, L"www.example.org", IURL_SETURL_FL_GUESS_PROTOCOL));
	CHECK(!link->lpVtbl->QueryInterface(link, &IID_IUniformResourceLocatorA, (void **)&narrow));
	CHECK(!narrow->lpVtbl->GetURL(narrow, &said) && !lstrcmpA(said, "http://www.example.org"));
	CoTaskMemFree(said);
	narrow->lpVtbl->Release(narrow);

	CHECK(GetTempPathW(ARRAYSIZE(folder), folder));
	wsprintfW(path, L"%sraven-link.url", folder);
	DeleteFileW(path);
	CHECK(!link->lpVtbl->QueryInterface(link, &IID_IPersistFile, (void **)&file));
	CHECK(!IPersistFile_IsDirty(file) && IPersistFile_GetCurFile(file, &name) == S_FALSE && !name);
	CHECK(!IPersistFile_Save(file, path, TRUE) && IPersistFile_IsDirty(file) == S_FALSE);
	CHECK(GetPrivateProfileStringW(L"InternetShortcut", L"URL", L"", text, ARRAYSIZE(text), path) && !lstrcmpW(text, L"http://www.example.org"));
	CHECK(!IPersistFile_GetCurFile(file, &name) && !lstrcmpiW(name, path));
	CoTaskMemFree(name);
	IPersistFile_Release(file);
	CHECK(!link->lpVtbl->Release(link));

	handle = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	CHECK(handle != INVALID_HANDLE_VALUE && WriteFile(handle, written, sizeof written - 1, &size, NULL) && CloseHandle(handle));
	CHECK(!CoCreateInstance(&CLSID_InternetShortcut, NULL, CLSCTX_INPROC_SERVER, &IID_IPersistFile, (void **)&file));
	CHECK(FAILED(IPersistFile_Load(file, L"C:\\nowhere\\none.url", STGM_READ)) && !IPersistFile_Load(file, path, STGM_READ));
	CHECK(!IPersistFile_QueryInterface(file, &IID_IUniformResourceLocatorW, (void **)&again) && !again->lpVtbl->GetURL(again, &address));
	CHECK(!lstrcmpW(address, L"https://example.org/page?a=1"));
	CoTaskMemFree(address);
	CHECK(!IPersistFile_QueryInterface(file, &IID_IPropertySetStorage, (void **)&sets));
	CHECK(!IPropertySetStorage_Open(sets, &FMTID_Intshcut, STGM_READ | STGM_SHARE_EXCLUSIVE, &set) && !IPropertyStorage_ReadMultiple(set, 2, wanted, values));
	CHECK(values[0].vt == VT_LPWSTR && !lstrcmpW(values[0].pwszVal, L"https://example.org/page?a=1") && values[1].vt == VT_I4 && values[1].lVal == 3);
	FreePropVariantArray(2, values);
	IPropertyStorage_Release(set);
	IPropertySetStorage_Release(sets);
	/* What else the file holds stays when it is written again. */
	CHECK(!again->lpVtbl->SetURL(again, L"https://example.org/other", 0) && !IPersistFile_Save(file, NULL, TRUE));
	CHECK(GetPrivateProfileStringW(L"InternetShortcut", L"HotKey", L"", text, ARRAYSIZE(text), path) && !lstrcmpW(text, L"0"));
	again->lpVtbl->Release(again);
	CHECK(!IPersistFile_Release(file) && DeleteFileW(path));
	CHECK(GetProcAddress(LoadLibraryW(L"ieframe.dll"), "OpenURL") && GetProcAddress(LoadLibraryW(L"shdocvw.dll"), "DllGetClassObject"));
	return 0;
}

int raven_entry(void)
{
	char said[64];
	DWORD written;
	const int failed = run();
	wsprintfA(said, failed ? "FAIL at line %d\n" : "%d checks passed\n", failed ? failed : checks);
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), said, (DWORD)lstrlenA(said), &written, NULL);
	ExitProcess(failed != 0);
}
