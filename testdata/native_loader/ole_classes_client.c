/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * What the registry says of an embedded class, the holders of its listeners, and the menus and keys it shares with its container. The exit
 * code names the first check that failed. */
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <ole2.h>

/* What the comparison of GUIDs in the headers becomes. */
int memcmp(const void *left, const void *right, size_t size)
{
	const unsigned char *a = left, *b = right;
	for (; size; --size, ++a, ++b)
		if (*a != *b)
			return *a - *b;
	return 0;
}

static const CLSID own_class = {0x6b1f2c10, 0x3d1e, 0x4a57, {0x9c, 0x11, 0x52, 0x41, 0x56, 0x45, 0x4e, 0x01}};
static const CLSID other_class = {0x6b1f2c10, 0x3d1e, 0x4a57, {0x9c, 0x11, 0x52, 0x41, 0x56, 0x45, 0x4e, 0x02}};
static const CLSID no_class = {0x6b1f2c10, 0x3d1e, 0x4a57, {0x9c, 0x11, 0x52, 0x41, 0x56, 0x45, 0x4e, 0x03}};
#define OWN_KEY L"Software\\Classes\\CLSID\\{6B1F2C10-3D1E-4A57-9C11-524156454E01}"
#define OTHER_KEY L"Software\\Classes\\CLSID\\{6B1F2C10-3D1E-4A57-9C11-524156454E02}"

static void put(const WCHAR *key, const WCHAR *text)
{
	RegSetValueW(HKEY_CURRENT_USER, key, REG_SZ, text, lstrlenW(text));
}

static BOOL is(LPOLESTR text, const WCHAR *wanted)
{
	const BOOL same = text && !lstrcmpW(text, wanted);
	CoTaskMemFree(text);
	return same;
}

static int names(void)
{
	LPOLESTR text = NULL;
	DWORD status = 0;
	CLSID clsid;
	if (ProgIDFromCLSID(&own_class, &text) || !is(text, L"Raven.Test.1") || ProgIDFromCLSID(&no_class, &text) != REGDB_E_CLASSNOTREG || text)
		return 10;
	if (CLSIDFromProgIDEx(L"Raven.Test.1", &clsid) || !IsEqualGUID(&clsid, &own_class))
		return 11;
	if (OleRegGetUserType(&own_class, USERCLASSTYPE_FULL, &text) || !is(text, L"Raven Test Object") ||
		OleRegGetUserType(&own_class, USERCLASSTYPE_SHORT, &text) || !is(text, L"Test") ||
		OleRegGetUserType(&own_class, USERCLASSTYPE_APPNAME, &text) || !is(text, L"Raven Test Object"))
		return 12;
	if (OleRegGetMiscStatus(&own_class, DVASPECT_CONTENT, &status) || status != 17 || OleRegGetMiscStatus(&own_class, DVASPECT_ICON, &status) || status != 2)
		return 13;
	return OleRegGetMiscStatus(&no_class, DVASPECT_ICON, &status) == REGDB_E_CLASSNOTREG && !CoIsOle1Class(&own_class) ? 0 : 14;
}

static int lists(void)
{
	IEnumOLEVERB *verbs, *copy;
	IEnumFORMATETC *formats;
	OLEVERB verb;
	FORMATETC format;
	ULONG count = 0;
	int seen = 0;
	if (OleRegEnumVerbs(&own_class, &verbs) || IEnumOLEVERB_Clone(verbs, &copy))
		return 20;
	while (IEnumOLEVERB_Next(verbs, 1, &verb, &count) == S_OK && count == 1) {
		if (verb.lVerb == 0 && is(verb.lpszVerbName, L"&Edit") && verb.fuFlags == 0 && verb.grfAttribs == 2)
			seen |= 1;
		else if (verb.lVerb == -3 && is(verb.lpszVerbName, L"Hide") && verb.fuFlags == 0 && verb.grfAttribs == 1)
			seen |= 2;
		else
			return 21;
	}
	if (seen != 3 || IEnumOLEVERB_Skip(copy, 2) != S_OK || IEnumOLEVERB_Skip(copy, 1) != S_FALSE)
		return 22;
	IEnumOLEVERB_Release(copy);
	IEnumOLEVERB_Release(verbs);
	if (OleRegEnumVerbs(&other_class, &verbs) != OLEOBJ_E_NOVERBS)
		return 23;
	if (OleRegEnumFormatEtc(&own_class, DATADIR_GET, &formats) || IEnumFORMATETC_Next(formats, 1, &format, NULL) || format.cfFormat != CF_UNICODETEXT ||
		format.dwAspect != DVASPECT_CONTENT || format.tymed != TYMED_HGLOBAL || IEnumFORMATETC_Next(formats, 1, &format, NULL) != S_FALSE)
		return 24;
	IEnumFORMATETC_Release(formats);
	if (OleRegEnumFormatEtc(&own_class, DATADIR_SET, &formats) || IEnumFORMATETC_Next(formats, 1, &format, NULL) ||
		format.cfFormat != RegisterClipboardFormatW(L"Raven Test Format"))
		return 25;
	IEnumFORMATETC_Release(formats);
	return 0;
}

static int replacements(void)
{
	CLSID clsid;
	IStorage *storage;
	WCHAR path[MAX_PATH], renamed[MAX_PATH + 8];
	HANDLE file;
	DWORD done;
	if (CoTreatAsClass(&own_class, &other_class) || CoGetTreatAsClass(&own_class, &clsid) || !IsEqualGUID(&clsid, &other_class))
		return 30;
	if (CoTreatAsClass(&own_class, &GUID_NULL) || CoGetTreatAsClass(&own_class, &clsid) != S_FALSE || CoTreatAsClass(&no_class, &own_class) != REGDB_E_CLASSNOTREG)
		return 31;
	if (OleGetAutoConvert(&own_class, &clsid) != REGDB_E_KEYMISSING || OleSetAutoConvert(&own_class, &other_class) || OleGetAutoConvert(&own_class, &clsid) ||
		!IsEqualGUID(&clsid, &other_class))
		return 32;
	GetTempPathW(MAX_PATH, path);
	GetTempFileNameW(path, L"ole", 0, path);
	if (StgCreateDocfile(path, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, &storage) || WriteClassStg(storage, &own_class) || OleDoAutoConvert(storage, &clsid) ||
		!IsEqualGUID(&clsid, &other_class) || ReadClassStg(storage, &clsid) || !IsEqualGUID(&clsid, &other_class) || GetConvertStg(storage) != S_OK)
		return 33;
	IStorage_Release(storage);
	if (GetClassFile(path, &clsid) || !IsEqualGUID(&clsid, &other_class) || OleSetAutoConvert(&own_class, &GUID_NULL))
		return 34;
	/* A pattern of the contents comes before the extension, and the extension needs no file. */
	file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	WriteFile(file, "..RAVEN", 7, &done, NULL);
	CloseHandle(file);
	if (GetClassFile(path, &clsid) || !IsEqualGUID(&clsid, &own_class))
		return 35;
	DeleteFileW(path);
	lstrcpyW(renamed, path);
	lstrcatW(renamed, L".rvntest");
	if (GetClassFile(renamed, &clsid) || !IsEqualGUID(&clsid, &own_class) || GetClassFile(L"C:\\no.extension\\name", &clsid) != MK_E_INVALIDEXTENSION)
		return 36;
	return 0;
}

/* An object whose data is one number, and a listener that notes what it hears. */
static ULONG WINAPI stays(void *self)
{
	(void)self;
	return 2;
}

static HRESULT WINAPI object_get(IDataObject *self, FORMATETC *format, STGMEDIUM *medium)
{
	(void)self;
	if (format->cfFormat != CF_TEXT)
		return DV_E_FORMATETC;
	medium->tymed = TYMED_HGLOBAL;
	medium->hGlobal = GlobalAlloc(GMEM_FIXED | GMEM_ZEROINIT, 16);
	medium->pUnkForRelease = NULL;
	return S_OK;
}

static int changes, with_data, renames, saves, closes;

static HRESULT WINAPI sink_query(IAdviseSink *self, REFIID iid, void **out)
{
	(void)iid;
	*out = self;
	return S_OK;
}

static void WINAPI sink_change(IAdviseSink *self, FORMATETC *format, STGMEDIUM *medium)
{
	(void)self;
	(void)format;
	++changes;
	with_data += medium->tymed == TYMED_HGLOBAL && medium->hGlobal;
}

static void WINAPI sink_rename(IAdviseSink *self, IMoniker *name)
{
	(void)self;
	(void)name;
	++renames;
}

static void WINAPI sink_save(IAdviseSink *self)
{
	(void)self;
	++saves;
}

static void WINAPI sink_close(IAdviseSink *self)
{
	(void)self;
	++closes;
}

static IDataObjectVtbl object_table;
static IAdviseSinkVtbl sink_table;

static int listeners(void)
{
	IDataObject object = {&object_table};
	IAdviseSink sink = {&sink_table};
	IDataAdviseHolder *holder;
	IOleAdviseHolder *document;
	IEnumSTATDATA *listed;
	STATDATA item;
	FORMATETC format = {CF_TEXT, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
	DWORD plain = 0, once = 0, quiet = 0;
	object_table.AddRef = (void *)stays;
	object_table.Release = (void *)stays;
	object_table.GetData = object_get;
	sink_table.QueryInterface = sink_query;
	sink_table.AddRef = (void *)stays;
	sink_table.Release = (void *)stays;
	sink_table.OnDataChange = sink_change;
	sink_table.OnRename = sink_rename;
	sink_table.OnSave = sink_save;
	sink_table.OnClose = sink_close;
	if (CreateDataAdviseHolder(&holder) || IDataAdviseHolder_Advise(holder, &object, &format, ADVF_PRIMEFIRST | ADVF_ONLYONCE, &sink, &once) || once || changes != 1 || with_data != 1)
		return 40;
	if (IDataAdviseHolder_Advise(holder, &object, &format, 0, &sink, &plain) || IDataAdviseHolder_Advise(holder, &object, &format, ADVF_ONLYONCE, &sink, &once) ||
		IDataAdviseHolder_Advise(holder, &object, &format, ADVF_NODATA | ADVF_DATAONSTOP, &sink, &quiet) || !plain || once == plain || quiet == once)
		return 41;
	if (IDataAdviseHolder_SendOnDataChange(holder, &object, 0, 0) || changes != 4 || with_data != 3)
		return 42;
	if (IDataAdviseHolder_SendOnDataChange(holder, &object, 0, 0) || changes != 6 || with_data != 4)
		return 43;
	if (IDataAdviseHolder_SendOnDataChange(holder, &object, 0, ADVF_DATAONSTOP) || changes != 7 || with_data != 5)
		return 44;
	if (IDataAdviseHolder_EnumAdvise(holder, &listed) || IEnumSTATDATA_Next(listed, 1, &item, NULL) || item.dwConnection != plain || item.pAdvSink != &sink ||
		IEnumSTATDATA_Skip(listed, 1) || IEnumSTATDATA_Next(listed, 1, &item, NULL) != S_FALSE)
		return 45;
	IEnumSTATDATA_Release(listed);
	if (IDataAdviseHolder_Unadvise(holder, plain) || IDataAdviseHolder_Unadvise(holder, plain) != OLE_E_NOCONNECTION || IDataAdviseHolder_Release(holder))
		return 46;
	if (CreateOleAdviseHolder(&document) || IOleAdviseHolder_Advise(document, &sink, &plain) || IOleAdviseHolder_SendOnRename(document, NULL) ||
		IOleAdviseHolder_SendOnSave(document) || IOleAdviseHolder_SendOnClose(document) || renames != 1 || saves != 1 || closes != 1)
		return 47;
	return IOleAdviseHolder_Unadvise(document, plain) || IOleAdviseHolder_Release(document) ? 48 : 0;
}

static int commands[2], popups[2];

static LRESULT CALLBACK count_messages(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	const int which = (int)GetWindowLongPtrW(window, GWLP_USERDATA);
	if (message == WM_COMMAND)
		++commands[which];
	if (message == WM_INITMENUPOPUP)
		++popups[which];
	return DefWindowProcW(window, message, wparam, lparam);
}

static void deliver(void)
{
	MSG message;
	while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE))
		DispatchMessageW(&message);
}

static int menus(void)
{
	static WNDCLASSW definition;
	OLEMENUGROUPWIDTHS widths = {{1, 1, 0, 0, 0, 0}};
	const HMENU bar = CreateMenu(), container = CreatePopupMenu(), object = CreatePopupMenu();
	HOLEMENU shared;
	HWND frame, active;
	definition.lpfnWndProc = count_messages;
	definition.lpszClassName = L"raven ole menu";
	RegisterClassW(&definition);
	frame = CreateWindowExW(0, L"raven ole menu", NULL, WS_OVERLAPPEDWINDOW, 0, 0, 200, 200, NULL, NULL, NULL, NULL);
	active = CreateWindowExW(0, L"raven ole menu", NULL, WS_CHILD, 0, 0, 10, 10, frame, NULL, NULL, NULL);
	SetWindowLongPtrW(active, GWLP_USERDATA, 1);
	AppendMenuW(bar, MF_POPUP, (UINT_PTR)container, L"Container");
	AppendMenuW(bar, MF_POPUP, (UINT_PTR)object, L"Object");
	shared = OleCreateMenuDescriptor(bar, &widths);
	if (!frame || !active || !shared || OleSetMenuDescriptor(shared, frame, active, NULL, NULL))
		return 50;
	SendMessageW(frame, WM_INITMENUPOPUP, (WPARAM)container, 0);
	PostMessageW(frame, WM_COMMAND, 100, 0);
	deliver();
	if (popups[0] != 1 || popups[1] || commands[0] != 1 || commands[1])
		return 51;
	SendMessageW(frame, WM_INITMENUPOPUP, (WPARAM)object, 1);
	PostMessageW(frame, WM_COMMAND, 100, 0);
	deliver();
	if (popups[1] != 1 || commands[0] != 1 || commands[1] != 1)
		return 52;
	if (OleSetMenuDescriptor(NULL, frame, NULL, NULL, NULL) || OleDestroyMenuDescriptor(shared))
		return 53;
	PostMessageW(frame, WM_COMMAND, 100, 0);
	deliver();
	if (commands[0] != 2 || commands[1] != 1)
		return 54;
	DestroyWindow(frame);
	return DestroyMenu(bar) ? 0 : 55;
}

static int calls(void)
{
	static ACCEL keys[2] = {{FVIRTKEY, VK_F5, 7}, {0, 'x', 8}};
	const HACCEL table = CreateAcceleratorTableW(keys, 2);
	static MSG message;
	WORD command = 0;
	DWORD thread = 5;
	GUID first, second;
	FILETIME now;
	message.message = WM_KEYDOWN;
	message.wParam = VK_F5;
	if (!IsAccelerator(table, 2, &message, &command) || command != 7)
		return 60;
	message.message = WM_CHAR;
	message.wParam = 'x';
	if (!IsAccelerator(table, 2, &message, &command) || command != 8)
		return 61;
	message.wParam = 'y';
	if (IsAccelerator(table, 2, &message, &command))
		return 62;
	if (CoGetCallerTID(&thread) != RPC_E_CALL_COMPLETE || thread || CoGetCurrentProcess() == 0)
		return 63;
	if (CoGetCurrentLogicalThreadId(&first) || CoGetCurrentLogicalThreadId(&second) || !IsEqualGUID(&first, &second) || IsEqualGUID(&first, &GUID_NULL))
		return 64;
	if (CoDisableCallCancellation(NULL) != CO_E_CANCEL_DISABLED || CoEnableCallCancellation(NULL) || CoDisableCallCancellation(NULL))
		return 65;
	return CoFileTimeNow(&now) || !now.dwHighDateTime || HIWORD(OleBuildVersion()) != 23 ? 66 : 0;
}

int raven_entry(void)
{
	int failed;
	OleInitialize(NULL);
	put(OWN_KEY, L"Raven Test Object");
	put(OWN_KEY L"\\ProgID", L"Raven.Test.1");
	put(OWN_KEY L"\\AuxUserType\\2", L"Test");
	put(OWN_KEY L"\\MiscStatus", L"2");
	put(OWN_KEY L"\\MiscStatus\\1", L"17");
	put(OWN_KEY L"\\Verb\\0", L"&Edit,0,2");
	put(OWN_KEY L"\\Verb\\-3", L"Hide,0,1");
	put(OWN_KEY L"\\DataFormats\\GetSet\\0", L"13,1,1,1");
	put(OWN_KEY L"\\DataFormats\\GetSet\\1", L"Raven Test Format,1,1,2");
	put(OTHER_KEY, L"Raven Other Object");
	put(L"Software\\Classes\\Raven.Test.1\\CLSID", L"{6B1F2C10-3D1E-4A57-9C11-524156454E01}");
	put(L"Software\\Classes\\.rvntest", L"Raven.Test.1");
	put(L"Software\\Classes\\FileType\\{6B1F2C10-3D1E-4A57-9C11-524156454E01}\\0", L"2,5,,524156454e");
	failed = names();
	if (!failed)
		failed = lists();
	if (!failed)
		failed = replacements();
	if (!failed)
		failed = listeners();
	if (!failed)
		failed = menus();
	if (!failed)
		failed = calls();
	OleUninitialize();
	return failed;
}
