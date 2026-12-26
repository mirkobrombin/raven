/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Shell.Application as scripts use it: folders and what is in them, their details, shortcuts, ZIP archives filled and emptied by copying, and what the
 * shell tells of the system. */
#define _WIN32_WINNT 0x0601
#define COBJMACROS
#include <windows.h>
#include <ole2.h>
#include <shlobj.h>
#include <shlwapi.h>

#define CHECK(condition) do { ++checks; if (!(condition)) return __LINE__; } while (0)

static int checks;
static IDispatch *shell;
static WCHAR folder[MAX_PATH], path[MAX_PATH], packed[MAX_PATH], taken[MAX_PATH];

/* ---- calling by name ---- */

static VARIANT text(const WCHAR *value)
{
	VARIANT made;
	made.vt = VT_BSTR;
	made.bstrVal = SysAllocString(value);
	return made;
}

static VARIANT number(LONG value)
{
	VARIANT made;
	made.vt = VT_I4;
	made.lVal = value;
	return made;
}

static VARIANT object(IDispatch *value)
{
	VARIANT made;
	made.vt = VT_DISPATCH;
	made.pdispVal = value;
	return made;
}

/* The arguments go in the order they are written in. */
static HRESULT call(IDispatch *on, const WCHAR *name, WORD kind, VARIANT *out, int count, VARIANT first, VARIANT second)
{
	WCHAR *names = (WCHAR *)name;
	DISPID id, put = DISPID_PROPERTYPUT;
	VARIANT arguments[2];
	DISPPARAMS given = {arguments, kind == DISPATCH_PROPERTYPUT ? &put : NULL, (UINT)count, kind == DISPATCH_PROPERTYPUT};
	const HRESULT status = IDispatch_GetIDsOfNames(on, &IID_NULL, &names, 1, 0, &id);
	arguments[count == 2] = first;
	arguments[count != 2] = second;
	if (out)
		VariantInit(out);
	return status ? status : IDispatch_Invoke(on, id, &IID_NULL, 0, kind, &given, out, NULL, NULL);
}

#define GET(on, name, out) call(on, name, DISPATCH_PROPERTYGET | DISPATCH_METHOD, out, 0, number(0), number(0))
#define ASK(on, name, out, first) call(on, name, DISPATCH_PROPERTYGET | DISPATCH_METHOD, out, 1, first, number(0))
#define ASK_TWO(on, name, out, first, second) call(on, name, DISPATCH_PROPERTYGET | DISPATCH_METHOD, out, 2, first, second)

static IDispatch *get(IDispatch *on, const WCHAR *name)
{
	VARIANT out;
	return on && !GET(on, name, &out) && out.vt == VT_DISPATCH ? out.pdispVal : NULL;
}

static IDispatch *ask(IDispatch *on, const WCHAR *name, VARIANT what)
{
	VARIANT out;
	return on && !ASK(on, name, &out, what) && out.vt == VT_DISPATCH ? out.pdispVal : NULL;
}

static BOOL says(IDispatch *on, const WCHAR *name, const WCHAR *expected)
{
	VARIANT out;
	return on && !GET(on, name, &out) && out.vt == VT_BSTR && !lstrcmpiW(out.bstrVal, expected);
}

static LONG count_of(IDispatch *list)
{
	VARIANT out;
	return list && !GET(list, L"Count", &out) && out.vt == VT_I4 ? out.lVal : -1;
}

static BOOL is(IDispatch *on, const WCHAR *name)
{
	VARIANT out;
	return on && !GET(on, name, &out) && out.vt == VT_BOOL && out.boolVal;
}

/* ---- files ---- */

static BOOL write_file(const WCHAR *where, const char *what, DWORD size)
{
	DWORD written;
	const HANDLE file = CreateFileW(where, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	const BOOL done = file != INVALID_HANDLE_VALUE && WriteFile(file, what, size, &written, NULL);
	CloseHandle(file);
	return done;
}

static BOOL holds(const WCHAR *where, const char *what, DWORD size)
{
	char bytes[64];
	DWORD got = 0;
	const HANDLE file = CreateFileW(where, GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
	const BOOL done = file != INVALID_HANDLE_VALUE && ReadFile(file, bytes, sizeof bytes, &got, NULL) && got == size;
	CloseHandle(file);
	while (done && got--)
		if (bytes[got] != what[got])
			return FALSE;
	return done;
}

static const WCHAR *in(const WCHAR *base, const WCHAR *name)
{
	lstrcpyW(path, base);
	PathAppendW(path, name);
	return path;
}

/* ---- the checks ---- */

static int folders(void)
{
	IDispatch *const here = ask(shell, L"NameSpace", text(folder)), *const items = get(here, L"Items");
	IDispatch *one, *walk_item = NULL;
	IEnumVARIANT *walk;
	VARIANT out;
	ULONG got;
	CHECK(here && says(here, L"Title", PathFindFileNameW(folder)) && count_of(items) == 3);
	CHECK(!ask(shell, L"NameSpace", text(in(folder, L"nowhere"))));
	CHECK((one = ask(here, L"ParseName", text(L"first.txt"))) && says(one, L"Name", L"first.txt") && says(one, L"Path", in(folder, L"first.txt")));
	CHECK(!is(one, L"IsFolder") && is(one, L"IsFileSystem") && !is(one, L"IsLink"));
	CHECK(!GET(one, L"Size", &out) && out.vt == VT_I4 && out.lVal == 5);
	CHECK(!GET(one, L"ModifyDate", &out) && out.vt == VT_DATE && out.date > 40000);
	CHECK(!ASK_TWO(here, L"GetDetailsOf", &out, object(one), number(0)) && !lstrcmpiW(out.bstrVal, L"first.txt"));
	CHECK(!ASK_TWO(here, L"GetDetailsOf", &out, number(0), number(1)) && !lstrcmpW(out.bstrVal, L"Size"));
	CHECK(!ASK_TWO(here, L"GetDetailsOf", &out, object(one), number(1)) && StrChrW(out.bstrVal, L'1'));
	CHECK((one = ask(here, L"ParseName", text(L"below"))) && is(one, L"IsFolder") && count_of(get(get(one, L"GetFolder"), L"Items")) == 1);
	CHECK(!GET(items, L"_NewEnum", &out) && !IUnknown_QueryInterface(out.punkVal, &IID_IEnumVARIANT, (void **)&walk) && !IEnumVARIANT_Next(walk, 1, &out, &got) && got == 1);
	walk_item = out.pdispVal;
	CHECK(walk_item && !GET(walk_item, L"Name", &out) && out.vt == VT_BSTR && *out.bstrVal);
	CHECK(!ASK(here, L"NewFolder", NULL, text(L"made")) && GetFileAttributesW(in(folder, L"made")) != INVALID_FILE_ATTRIBUTES && RemoveDirectoryW(path));
	/* A special folder by its number, and what a script asks of it most. */
	CHECK((one = get(ask(shell, L"NameSpace", number(CSIDL_DESKTOPDIRECTORY)), L"Self")) && !GET(one, L"Path", &out) && out.vt == VT_BSTR && out.bstrVal[1] == L':');
	CHECK(!GET(get(get(here, L"ParentFolder"), L"Self"), L"Path", &out) && StrStrIW(folder, out.bstrVal) == folder);
	return 0;
}

static int shortcuts(void)
{
	IShellLinkW *link;
	IPersistFile *file;
	IDispatch *one;
	VARIANT out;
	CHECK(!CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&link) && !IShellLinkW_QueryInterface(link, &IID_IPersistFile, (void **)&file));
	CHECK(!IShellLinkW_SetPath(link, in(folder, L"first.txt")) && !IShellLinkW_SetArguments(link, L"-a") && !IPersistFile_Save(file, in(folder, L"way.lnk"), TRUE));
	CHECK((one = get(ask(ask(shell, L"NameSpace", text(folder)), L"ParseName", text(L"way.lnk")), L"GetLink")) && says(one, L"Path", in(folder, L"first.txt")) && says(one, L"Arguments", L"-a"));
	CHECK(!call(one, L"Arguments", DISPATCH_PROPERTYPUT, NULL, 1, text(L"-b"), number(0)) && !GET(one, L"Save", &out));
	CHECK((one = get(ask(ask(shell, L"NameSpace", text(folder)), L"ParseName", text(L"way.lnk")), L"GetLink")) && says(one, L"Arguments", L"-b"));
	CHECK(DeleteFileW(in(folder, L"way.lnk")));
	return 0;
}

/* The way scripts make an archive: one with nothing in it, into which files are then copied. */
static int archives(void)
{
	static const char empty[22] = {'P', 'K', 5, 6};
	IDispatch *archive, *inside, *away;
	VARIANT out;
	CHECK(write_file(packed, empty, sizeof empty) && (archive = ask(shell, L"NameSpace", text(packed))) && !count_of(get(archive, L"Items")));
	CHECK(!ASK(archive, L"CopyHere", NULL, text(in(folder, L"first.txt"))) && count_of(get(archive, L"Items")) == 1);
	CHECK(!ASK_TWO(archive, L"CopyHere", NULL, text(in(folder, L"below")), number(FOF_SILENT)) && count_of(get(archive, L"Items")) == 2);
	CHECK((inside = ask(archive, L"ParseName", text(L"below"))) && is(inside, L"IsFolder") && count_of(get(get(inside, L"GetFolder"), L"Items")) == 1);
	CHECK(!GET(ask(archive, L"ParseName", text(L"first.txt")), L"Size", &out) && out.lVal == 5);
	CHECK(CreateDirectoryW(taken, NULL) && (away = ask(shell, L"NameSpace", text(taken))));
	CHECK(!ASK_TWO(away, L"CopyHere", NULL, object(get(archive, L"Items")), number(FOF_SILENT | FOF_NOCONFIRMATION)));
	CHECK(holds(in(taken, L"first.txt"), "first", 5) && holds(in(taken, L"below\\second.txt"), "second second second second", 27));
	/* What stands inside an archive has a path that leads through it. */
	CHECK((inside = ask(shell, L"NameSpace", text(in(packed, L"below")))) && count_of(get(inside, L"Items")) == 1 && says(inside, L"Title", L"below"));
	return 0;
}

static int about_system(void)
{
	IDispatch *windows;
	VARIANT out;
	CHECK(!ASK(shell, L"GetSystemInformation", &out, text(L"PhysicalMemoryInstalled")) && out.vt == VT_R8 && out.dblVal > 1e8);
	CHECK(!ASK(shell, L"GetSystemInformation", &out, text(L"DoubleClickTime")) && out.vt == VT_I4 && out.lVal == (LONG)GetDoubleClickTime());
	CHECK(!ASK(shell, L"IsServiceRunning", &out, text(L"no such service")) && out.vt == VT_BOOL && !out.boolVal);
	CHECK((windows = get(shell, L"Windows")) && !count_of(windows));
	CHECK(get(shell, L"Application") == shell);
	return 0;
}

static int run(void)
{
	CLSID class;
	int failed;
	CHECK(!CLSIDFromProgID(L"Shell.Application", &class) && !CoCreateInstance(&class, NULL, CLSCTX_INPROC_SERVER, &IID_IDispatch, (void **)&shell));
	GetTempPathW(MAX_PATH, folder);
	PathAppendW(folder, L"raven-shell-automation");
	CHECK(CreateDirectoryW(folder, NULL) && CreateDirectoryW(in(folder, L"below"), NULL));
	lstrcpyW(packed, folder);
	lstrcatW(packed, L".zip");
	lstrcpyW(taken, folder);
	lstrcatW(taken, L"-taken");
	CHECK(write_file(in(folder, L"first.txt"), "first", 5) && write_file(in(folder, L"other.dat"), "", 0) && write_file(in(folder, L"below\\second.txt"), "second second second second", 27));
	if ((failed = folders()) || (failed = shortcuts()) || (failed = archives()) || (failed = about_system()))
		return failed;
	return 0;
}

int raven_entry(void)
{
	char said[64];
	DWORD written;
	int failed;
	CoInitialize(NULL);
	failed = run();
	wsprintfA(said, failed ? "FAIL at line %d\n" : "%d checks passed\n", failed ? failed : checks);
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), said, (DWORD)lstrlenA(said), &written, NULL);
	ExitProcess(failed != 0);
}
