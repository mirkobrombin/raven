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
