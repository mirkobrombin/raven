/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: what the registry says of a class that is embedded in documents: its names, its verbs, the formats of its data,
 * the class that takes its place, and the class of a file. */
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <ole2.h>

#include "classes.h"

HRESULT raven_enum_formats(const FORMATETC *formats, ULONG count, IEnumFORMATETC **out);

HRESULT raven_task_text(const WCHAR *text, LPOLESTR *out)
{
	const SIZE_T size = (lstrlenW(text) + 1) * sizeof(WCHAR);
	*out = CoTaskMemAlloc(size);
	if (!*out)
		return E_OUTOFMEMORY;
	CopyMemory(*out, text, size);
	return S_OK;
}

static BOOL key_exists(HKEY root, const WCHAR *key)
{
	HKEY handle;
	if (RegOpenKeyExW(root, key, 0, KEY_READ, &handle))
		return FALSE;
	RegCloseKey(handle);
	return TRUE;
}

static BOOL class_exists(REFCLSID clsid)
{
	WCHAR key[MAX_PATH];
	raven_class_key(clsid, L"", key);
	return key_exists(HKEY_CLASSES_ROOT, key);
}

/* A number in decimal, with a sign, and where it ends. */
static LONG number_at(const WCHAR **text)
{
	const WCHAR *at = *text;
	LONG value = 0;
	while (*at == ' ')
		++at;
	const BOOL negative = *at == '-';
	for (at += negative; *at >= '0' && *at <= '9'; ++at)
		value = value * 10 + (*at - '0');
	*text = at;
	return negative ? -value : value;
}

/* The next part of a list separated by commas, which ends there; the empty text after the last one. */
static WCHAR *next_part(WCHAR **list)
{
	WCHAR *part = *list, *at = part;
	while (*at && *at != ',')
		++at;
	if (*at)
		*at++ = 0;
	*list = at;
	return part;
}

HRESULT WINAPI ProgIDFromCLSID(REFCLSID clsid, LPOLESTR *identifier)
{
	WCHAR key[MAX_PATH], text[MAX_PATH];
	if (!clsid || !identifier)
		return E_INVALIDARG;
	*identifier = NULL;
	raven_class_key(clsid, L"\\ProgID", key);
	return raven_class_value(key, NULL, text, MAX_PATH) ? raven_task_text(text, identifier) : REGDB_E_CLASSNOTREG;
}

/* The identifier of a class no program has installed yet leads nowhere: there is no directory to install it from. */
HRESULT WINAPI CLSIDFromProgIDEx(LPCOLESTR identifier, LPCLSID clsid)
{
	return CLSIDFromProgID(identifier, clsid);
}

HRESULT WINAPI OleRegGetUserType(REFCLSID clsid, DWORD form, LPOLESTR *type)
{
	WCHAR key[MAX_PATH], text[MAX_PATH];
	if (!clsid || !type || form < USERCLASSTYPE_FULL || form > USERCLASSTYPE_APPNAME)
		return E_INVALIDARG;
	*type = NULL;
	if (!class_exists(clsid))
		return REGDB_E_CLASSNOTREG;
	/* The short name and the program's are beside the full one, which stands for those a class lacks. */
	raven_class_key(clsid, form == USERCLASSTYPE_SHORT ? L"\\AuxUserType\\2" : L"\\AuxUserType\\3", key);
	if (form != USERCLASSTYPE_FULL && raven_class_value(key, NULL, text, MAX_PATH))
		return raven_task_text(text, type);
	raven_class_key(clsid, L"", key);
	return raven_class_value(key, NULL, text, MAX_PATH) ? raven_task_text(text, type) : REGDB_E_READREGDB;
}

HRESULT WINAPI OleRegGetMiscStatus(REFCLSID clsid, DWORD aspect, DWORD *status)
{
	WCHAR key[MAX_PATH], subkey[40], text[32];
	const WCHAR *at = text;
	if (!clsid || !status)
		return E_INVALIDARG;
	*status = 0;
	if (!class_exists(clsid))
		return REGDB_E_CLASSNOTREG;
	wsprintfW(subkey, L"\\MiscStatus\\%u", aspect);
	raven_class_key(clsid, subkey, key);
	if (!raven_class_value(key, NULL, text, 32)) {
		raven_class_key(clsid, L"\\MiscStatus", key);
		if (!raven_class_value(key, NULL, text, 32))
			return S_OK;
	}
	*status = (DWORD)number_at(&at);
	return S_OK;
}

/* --- The verbs of a class. --- */

typedef struct {
	OLEVERB verb;
	WCHAR name[64];
} class_verb;

typedef struct {
	IEnumOLEVERB iface;
	LONG refs;
	ULONG count, next;
	class_verb verbs[];
} verb_list;

static const IEnumOLEVERBVtbl verb_vtbl;

static verb_list *new_verb_list(ULONG count)
{
	verb_list *list = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *list + count * sizeof(class_verb));
	if (list) {
		list->iface.lpVtbl = (IEnumOLEVERBVtbl *)&verb_vtbl;
		list->refs = 1;
		list->count = count;
	}
	return list;
}

static HRESULT WINAPI verbs_QueryInterface(IEnumOLEVERB *iface, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IEnumOLEVERB) ? iface : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IEnumOLEVERB_AddRef(iface);
	return S_OK;
}

static ULONG WINAPI verbs_AddRef(IEnumOLEVERB *iface)
{
	return InterlockedIncrement(&((verb_list *)iface)->refs);
}

static ULONG WINAPI verbs_Release(IEnumOLEVERB *iface)
{
	const LONG refs = InterlockedDecrement(&((verb_list *)iface)->refs);
	if (!refs)
		HeapFree(GetProcessHeap(), 0, iface);
	return refs;
}

static HRESULT WINAPI verbs_Next(IEnumOLEVERB *iface, ULONG wanted, OLEVERB *out, ULONG *fetched)
{
	verb_list *self = (verb_list *)iface;
	ULONG given = 0;
	if (!out || (wanted > 1 && !fetched))
		return E_INVALIDARG;
	for (; given < wanted && self->next < self->count; ++given, ++self->next) {
		out[given] = self->verbs[self->next].verb;
		if (FAILED(raven_task_text(self->verbs[self->next].name, &out[given].lpszVerbName)))
			break;
	}
	if (fetched)
		*fetched = given;
	return given == wanted ? S_OK : S_FALSE;
}

static HRESULT WINAPI verbs_Skip(IEnumOLEVERB *iface, ULONG count)
{
	verb_list *self = (verb_list *)iface;
	const ULONG left = self->count - self->next;
	self->next += count < left ? count : left;
	return count <= left ? S_OK : S_FALSE;
}

static HRESULT WINAPI verbs_Reset(IEnumOLEVERB *iface)
{
	((verb_list *)iface)->next = 0;
	return S_OK;
}

static HRESULT WINAPI verbs_Clone(IEnumOLEVERB *iface, IEnumOLEVERB **out)
{
	verb_list *self = (verb_list *)iface, *copy;
	if (!out)
		return E_POINTER;
	copy = new_verb_list(self->count);
	*out = copy ? &copy->iface : NULL;
	if (!copy)
		return E_OUTOFMEMORY;
	copy->next = self->next;
	CopyMemory(copy->verbs, self->verbs, self->count * sizeof(class_verb));
	return S_OK;
}

static const IEnumOLEVERBVtbl verb_vtbl = {verbs_QueryInterface, verbs_AddRef, verbs_Release, verbs_Next, verbs_Skip, verbs_Reset, verbs_Clone};

/* Each verb is a subkey named with its number, whose text is "name, menu flags, attributes". */
HRESULT WINAPI OleRegEnumVerbs(REFCLSID clsid, IEnumOLEVERB **out)
{
	WCHAR key[MAX_PATH], name[16], text[128];
	HKEY handle;
	DWORD count = 0, index;
	if (!clsid || !out)
		return E_INVALIDARG;
	*out = NULL;
	if (!class_exists(clsid))
		return REGDB_E_CLASSNOTREG;
	raven_class_key(clsid, L"\\Verb", key);
	if (RegOpenKeyExW(HKEY_CLASSES_ROOT, key, 0, KEY_READ, &handle))
		return OLEOBJ_E_NOVERBS;
	RegQueryInfoKeyW(handle, NULL, NULL, NULL, &count, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
	verb_list *list = count ? new_verb_list(count) : NULL;
	if (!list) {
		RegCloseKey(handle);
		return count ? E_OUTOFMEMORY : OLEOBJ_E_NOVERBS;
	}
	list->count = 0;
	for (index = 0; index < count; ++index) {
		class_verb *entry = &list->verbs[list->count];
		const WCHAR *number = name, *flags;
		WCHAR *rest = text;
		DWORD room = 16;
		LONG size = sizeof text;
		if (RegEnumKeyExW(handle, index, name, &room, NULL, NULL, NULL, NULL) || RegQueryValueW(handle, name, text, &size))
			continue;
		entry->verb.lVerb = number_at(&number);
		lstrcpynW(entry->name, next_part(&rest), 64);
		flags = next_part(&rest);
		entry->verb.fuFlags = (DWORD)number_at(&flags);
		flags = next_part(&rest);
		entry->verb.grfAttribs = (DWORD)number_at(&flags);
		++list->count;
	}
	RegCloseKey(handle);
	*out = &list->iface;
	return S_OK;
}

/* The formats a class gives or takes: subkeys of DataFormats\GetSet whose text is "format, aspects, media, directions", with a format
 * known by its number or by its name. */
HRESULT WINAPI OleRegEnumFormatEtc(REFCLSID clsid, DWORD direction, IEnumFORMATETC **out)
{
	FORMATETC formats[32];
	WCHAR key[MAX_PATH], name[16], text[128];
	HKEY handle;
	ULONG count = 0;
	DWORD index;
	if (!clsid || !out || (direction != DATADIR_GET && direction != DATADIR_SET))
		return E_INVALIDARG;
	*out = NULL;
	if (!class_exists(clsid))
		return REGDB_E_CLASSNOTREG;
	raven_class_key(clsid, L"\\DataFormats\\GetSet", key);
	if (RegOpenKeyExW(HKEY_CLASSES_ROOT, key, 0, KEY_READ, &handle))
		return REGDB_E_KEYMISSING;
	for (index = 0; count < 32; ++index) {
		WCHAR *rest = text, *format;
		const WCHAR *at;
		DWORD room = 16;
		LONG size = sizeof text;
		if (RegEnumKeyExW(handle, index, name, &room, NULL, NULL, NULL, NULL))
			break;
		if (RegQueryValueW(handle, name, text, &size))
			continue;
		at = format = next_part(&rest);
		const LONG number = number_at(&at);
		formats[count].cfFormat = (CLIPFORMAT)(*format && !*at ? number : (LONG)RegisterClipboardFormatW(format));
		formats[count].ptd = NULL;
		formats[count].lindex = -1;
		at = next_part(&rest);
		formats[count].dwAspect = (DWORD)number_at(&at);
		at = next_part(&rest);
		formats[count].tymed = (DWORD)number_at(&at);
		at = next_part(&rest);
		if ((DWORD)number_at(&at) & direction)
			++count;
	}
	RegCloseKey(handle);
	return raven_enum_formats(formats, count, out);
}

/* --- Classes that take the place of others. --- */

static HRESULT write_class(REFCLSID clsid, const WCHAR *subkey, REFCLSID value)
{
	WCHAR key[MAX_PATH], text[40];
	raven_class_key(clsid, subkey, key);
	if (!value) {
		const LONG status = RegDeleteKeyW(HKEY_CLASSES_ROOT, key);
		return status && status != ERROR_FILE_NOT_FOUND ? REGDB_E_WRITEREGDB : S_OK;
	}
	StringFromGUID2(value, text, 40);
	return RegSetValueW(HKEY_CLASSES_ROOT, key, REG_SZ, text, lstrlenW(text)) ? REGDB_E_WRITEREGDB : S_OK;
}

static BOOL read_class(REFCLSID clsid, const WCHAR *subkey, CLSID *value)
{
	WCHAR key[MAX_PATH], text[40];
	raven_class_key(clsid, subkey, key);
	return raven_class_value(key, NULL, text, 40) && SUCCEEDED(CLSIDFromString(text, value));
}

/* A null class ends the emulation, or gives way to the one the class was installed with; so does the class itself. */
HRESULT WINAPI CoTreatAsClass(REFCLSID original, REFCLSID replacement)
{
	CLSID installed;
	if (!original || !replacement)
		return E_INVALIDARG;
	if (!class_exists(original))
		return REGDB_E_CLASSNOTREG;
	if (IsEqualGUID(original, replacement))
		return write_class(original, L"\\TreatAs", NULL);
	if (!IsEqualGUID(replacement, &GUID_NULL))
		return write_class(original, L"\\TreatAs", replacement);
	return write_class(original, L"\\TreatAs", read_class(original, L"\\AutoTreatAs", &installed) ? &installed : NULL);
}

HRESULT WINAPI OleGetAutoConvert(REFCLSID original, LPCLSID replacement)
{
	if (!original || !replacement)
		return E_INVALIDARG;
	*replacement = GUID_NULL;
	if (!class_exists(original))
		return REGDB_E_CLASSNOTREG;
	return read_class(original, L"\\AutoConvertTo", replacement) ? S_OK : REGDB_E_KEYMISSING;
}

HRESULT WINAPI OleSetAutoConvert(REFCLSID original, REFCLSID replacement)
{
	if (!original || !replacement)
		return E_INVALIDARG;
	if (!class_exists(original))
		return REGDB_E_CLASSNOTREG;
	return write_class(original, L"\\AutoConvertTo", IsEqualGUID(replacement, &GUID_NULL) || IsEqualGUID(original, replacement) ? NULL : replacement);
}

/* The object in a storage becomes one of the class its own is converted to, which reads the data as it finds it. */
HRESULT WINAPI OleDoAutoConvert(IStorage *storage, LPCLSID replacement)
{
	CLSID original;
	CLIPFORMAT format = 0;
	LPOLESTR type = NULL;
	if (!storage || !replacement)
		return E_INVALIDARG;
	*replacement = GUID_NULL;
	HRESULT result = ReadClassStg(storage, &original);
	if (FAILED(result))
		return result;
	*replacement = original;
	result = OleGetAutoConvert(&original, replacement);
	if (FAILED(result)) {
		*replacement = original;
		return result;
	}
	result = WriteClassStg(storage, replacement);
	if (FAILED(result))
		return result;
	ReadFmtUserTypeStg(storage, &format, NULL);
	OleRegGetUserType(replacement, USERCLASSTYPE_FULL, &type);
	result = WriteFmtUserTypeStg(storage, format, type ? type : (LPOLESTR)L"");
	CoTaskMemFree(type);
	return SUCCEEDED(result) ? SetConvertStg(storage, TRUE) : result;
}

/* --- The class of a file. --- */

/* The bytes a text of hexadecimal digits stands for; how many there are, or -1. */
static int bytes_of(const WCHAR *text, BYTE *bytes, int capacity)
{
	int count = 0;
	for (; *text == ' '; ++text)
		;
	for (; *text && *text != ' '; ++text, ++count) {
		const WCHAR digit = *text | 0x20;
		const int value = *text >= '0' && *text <= '9' ? *text - '0' : digit >= 'a' && digit <= 'f' ? digit - 'a' + 10 : -1;
		if (value < 0 || count / 2 >= capacity)
			return -1;
		bytes[count / 2] = (BYTE)(count & 1 ? bytes[count / 2] | value : value << 4);
	}
	return count & 1 ? -1 : count / 2;
}

/* "offset, size, mask, value": whether the bytes of the file at the offset, from its end when that is negative, are the value where the
 * mask has ones. */
static BOOL pattern_matches(HANDLE file, WCHAR *pattern)
{
	BYTE mask[64], value[64], found[64];
	const WCHAR *at = next_part(&pattern);
	const LONG offset = number_at(&at);
	at = next_part(&pattern);
	const LONG size = number_at(&at);
	const int masked = bytes_of(next_part(&pattern), mask, 64), valued = bytes_of(next_part(&pattern), value, 64);
	DWORD done = 0;
	LONG index;
	if (size <= 0 || size > 64 || valued != size || (masked && masked != size))
		return FALSE;
	if (SetFilePointer(file, offset, NULL, offset < 0 ? FILE_END : FILE_BEGIN) == INVALID_SET_FILE_POINTER || !ReadFile(file, found, (DWORD)size, &done, NULL) || done != (DWORD)size)
		return FALSE;
	for (index = 0; index < size; ++index)
		if ((found[index] & (masked ? mask[index] : 0xff)) != value[index])
			return FALSE;
	return TRUE;
}

/* The class whose patterns under HKEY_CLASSES_ROOT\FileType one of the file's matches. */
static BOOL class_of_contents(HANDLE file, CLSID *clsid)
{
	WCHAR name[40], pattern[16], text[MAX_PATH];
	HKEY types, type;
	DWORD index, at, room = 40;
	BOOL found = FALSE;
	if (RegOpenKeyExW(HKEY_CLASSES_ROOT, L"FileType", 0, KEY_READ, &types))
		return FALSE;
	for (index = 0; !found && !RegEnumKeyExW(types, index, name, &room, NULL, NULL, NULL, NULL); ++index, room = 40) {
		if (RegOpenKeyExW(types, name, 0, KEY_READ, &type))
			continue;
		room = 16;
		for (at = 0; !found && !RegEnumKeyExW(type, at, pattern, &room, NULL, NULL, NULL, NULL); ++at, room = 16) {
			LONG size = sizeof text;
			found = !RegQueryValueW(type, pattern, text, &size) && pattern_matches(file, text) && SUCCEEDED(CLSIDFromString(name, clsid));
		}
		RegCloseKey(type);
	}
	RegCloseKey(types);
	return found;
}

/* The class a compound file names, else the one its contents have a pattern of, else the one of its extension. */
HRESULT WINAPI GetClassFile(LPCOLESTR path, CLSID *clsid)
{
	WCHAR identifier[MAX_PATH];
	const WCHAR *extension = NULL, *at;
	IStorage *storage;
	if (!path || !clsid)
		return E_INVALIDARG;
	*clsid = GUID_NULL;
	if (StgIsStorageFile(path) == S_OK && SUCCEEDED(StgOpenStorage(path, NULL, STGM_READ | STGM_SHARE_DENY_WRITE, NULL, 0, &storage))) {
		const HRESULT result = ReadClassStg(storage, clsid);
		IStorage_Release(storage);
		if (SUCCEEDED(result) && !IsEqualGUID(clsid, &GUID_NULL))
			return S_OK;
	}
	const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
	if (file != INVALID_HANDLE_VALUE) {
		const BOOL found = class_of_contents(file, clsid);
		CloseHandle(file);
		if (found)
			return S_OK;
	}
	for (at = path; *at; ++at)
		extension = *at == '.' ? at : *at == '\\' || *at == '/' || *at == ':' ? NULL : extension;
	if (!extension || !raven_class_value(extension, NULL, identifier, MAX_PATH) || FAILED(CLSIDFromProgID(identifier, clsid))) {
		*clsid = GUID_NULL;
		return MK_E_INVALIDEXTENSION;
	}
	return S_OK;
}

HRESULT WINAPI CoGetPSClsid(REFIID iid, CLSID *clsid)
{
	WCHAR key[MAX_PATH] = L"Interface\\", text[40];
	if (!iid || !clsid)
		return E_INVALIDARG;
	StringFromGUID2(iid, key + lstrlenW(key), 40);
	lstrcatW(key, L"\\ProxyStubClsid32");
	return raven_class_value(key, NULL, text, 40) && SUCCEEDED(CLSIDFromString(text, clsid)) ? S_OK : REGDB_E_IIDNOTREG;
}

/* The programs of OLE 1 talked over DDE, and none is left. */
BOOL WINAPI CoIsOle1Class(REFCLSID clsid)
{
	return FALSE;
}
