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
