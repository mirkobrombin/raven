/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The monikers of the system: how they compose and compare, their names, their form in a stream, and what they lead to. The exit code names
 * the first check that failed. */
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

static const IID known_iid = {0x00000000, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
static const CLSID table_class = {0x00000323, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};

static BOOL named(IMoniker *item, const WCHAR *wanted)
{
	IBindCtx *context;
	LPOLESTR name = NULL;
	CreateBindCtx(0, &context);
	const BOOL same = item && !IMoniker_GetDisplayName(item, context, NULL, &name) && !lstrcmpiW(name, wanted);
	CoTaskMemFree(name);
	IBindCtx_Release(context);
	return same;
}

static IMoniker *file(const WCHAR *path)
{
	IMoniker *made = NULL;
	CreateFileMoniker(path, &made);
	return made;
}

static IMoniker *item(const WCHAR *text)
{
	IMoniker *made = NULL;
	CreateItemMoniker(L"!", text, &made);
	return made;
}

static int composing(void)
{
	IMoniker *book = file(L"C:\\work\\book.xls"), *sheet = item(L"Sheet1"), *cell = item(L"A1"), *up = file(L"..\\data\\other.xls"), *whole, *longer, *back, *none = book;
	IEnumMoniker *parts;
	IMoniker *part;
	DWORD kind = 0;
	if (CreateGenericComposite(book, sheet, &whole) || CreateGenericComposite(whole, cell, &longer) || !named(longer, L"C:\\work\\book.xls!Sheet1!A1"))
		return 10;
	if (IMoniker_IsSystemMoniker(longer, &kind) || kind != MKSYS_GENERICCOMPOSITE || IMoniker_Enum(longer, FALSE, &parts) || IEnumMoniker_Next(parts, 1, &part, NULL) ||
		IMoniker_IsEqual(part, cell) || IEnumMoniker_Skip(parts, 2) || IEnumMoniker_Next(parts, 1, &part, NULL) != S_FALSE)
		return 11;
	/* The inverse takes away what it was made from, part by part. */
	if (IMoniker_Inverse(sheet, &back) || CreateGenericComposite(whole, back, &part) || IMoniker_IsEqual(part, book) != S_OK)
		return 12;
	if (IMoniker_Inverse(longer, &back) || CreateGenericComposite(longer, back, &none) || none)
		return 13;
	if (IMoniker_ComposeWith(book, up, TRUE, &part) || !named(part, L"C:\\work\\data\\other.xls") || IMoniker_ComposeWith(book, sheet, TRUE, &part) != MK_E_NEEDGENERIC)
		return 14;
	return IMoniker_ComposeWith(book, book, FALSE, &part) == MK_E_SYNTAX && !part ? 0 : 15;
}

static int comparing(void)
{
	IMoniker *book = file(L"C:\\work\\one\\book.xls"), *same = file(L"c:\\WORK\\one\\BOOK.xls"), *other = file(L"C:\\work\\two\\deep\\text.doc"), *far_file = file(L"D:\\far.doc"), *first, *second,
		*found;
	DWORD left, right;
	if (IMoniker_IsEqual(book, same) != S_OK || IMoniker_IsEqual(book, other) != S_FALSE || IMoniker_Hash(book, &left) || IMoniker_Hash(same, &right) || left != right)
		return 20;
	if (IMoniker_CommonPrefixWith(book, other, &found) || !named(found, L"C:\\work") || IMoniker_CommonPrefixWith(book, same, &found) != MK_S_US ||
		IMoniker_CommonPrefixWith(book, far_file, &found) != MK_E_NOPREFIX || found)
		return 21;
	if (IMoniker_RelativePathTo(book, other, &found) || !named(found, L"..\\..\\two\\deep\\text.doc") || IMoniker_ComposeWith(book, found, FALSE, &found) ||
		IMoniker_IsEqual(found, other) != S_OK)
		return 22;
	if (IMoniker_RelativePathTo(book, far_file, &found) != MK_S_HIM || found != far_file)
		return 23;
	CreateGenericComposite(book, item(L"Sheet1"), &first);
	CreateGenericComposite(book, item(L"Sheet2"), &second);
	if (MonikerCommonPrefixWith(first, second, &found) || IMoniker_IsEqual(found, book) != S_OK || MonikerCommonPrefixWith(first, book, &found) != MK_S_HIM)
		return 24;
	return IMoniker_RelativePathTo(first, second, &found) || !named(found, L"\\..!Sheet2") ? 25 : 0;
}

static int streams(void)
{
	static const LARGE_INTEGER start;
	IMoniker *whole, *read, *one = file(L"..\\up\\\x4e2d.txt"), *two = item(L"caf\xe9 \x4e2d");
	IStream *stream;
	STATSTG stat;
	ULARGE_INTEGER most;
	if (CreateGenericComposite(one, two, &whole) || CreateStreamOnHGlobal(NULL, TRUE, &stream) || OleSaveToStream((IPersistStream *)whole, stream))
		return 30;
	if (IStream_Stat(stream, &stat, STATFLAG_NONAME) || IMoniker_GetSizeMax(whole, &most) || stat.cbSize.QuadPart > most.QuadPart + sizeof(CLSID))
		return 31;
	if (IStream_Seek(stream, start, STREAM_SEEK_SET, NULL) || OleLoadFromStream(stream, &IID_IMoniker, (void **)&read) || IMoniker_IsEqual(whole, read) != S_OK)
		return 32;
	/* The class moniker is kept as its class and a count of nothing. */
	if (CreateClassMoniker(&table_class, &one) || CreateStreamOnHGlobal(NULL, TRUE, &stream) || OleSaveToStream((IPersistStream *)one, stream) ||
		IStream_Stat(stream, &stat, STATFLAG_NONAME) || stat.cbSize.QuadPart != 36)
		return 33;
	return IStream_Seek(stream, start, STREAM_SEEK_SET, NULL) || OleLoadFromStream(stream, &IID_IMoniker, (void **)&read) || IMoniker_IsEqual(one, read) != S_OK ? 34 : 0;
}

/* A container with one item, "it", which is the container itself. */
static ULONG WINAPI stays(void *self)
{
	(void)self;
	return 2;
}

static HRESULT WINAPI container_query(IOleItemContainer *self, REFIID iid, void **out)
{
	*out = IsEqualIID(iid, &known_iid) || IsEqualIID(iid, &IID_IOleItemContainer) || IsEqualIID(iid, &IID_IParseDisplayName) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static HRESULT WINAPI container_parse(IOleItemContainer *self, IBindCtx *context, LPOLESTR name, ULONG *eaten, IMoniker **out)
{
	(void)self;
	(void)context;
	*eaten = (ULONG)lstrlenW(name);
	return CreateItemMoniker(L"!", name + 1, out);
}

static HRESULT WINAPI container_get(IOleItemContainer *self, LPOLESTR name, DWORD speed, IBindCtx *context, REFIID iid, void **out)
{
	(void)speed;
	(void)context;
	*out = NULL;
	return lstrcmpW(name, L"it") ? MK_E_NOOBJECT : IOleItemContainer_QueryInterface(self, iid, out);
}

static IOleItemContainerVtbl container_table;

static int binding(void)
{
	static IOleItemContainer container = {&container_table};
	IRunningObjectTable *table;
	IBindCtx *context;
	IMoniker *found, *whole, *path = file(L"C:\\no such folder\\document.rvn");
	IUnknown *object;
	IClassFactory *factory;
	FILETIME changed;
	ULONG eaten = 0;
	DWORD cookie;
	container_table.QueryInterface = container_query;
	container_table.AddRef = (void *)stays;
	container_table.Release = (void *)stays;
	container_table.ParseDisplayName = container_parse;
	container_table.GetObject = container_get;
	CreateBindCtx(0, &context);
	if (CreatePointerMoniker((IUnknown *)&container, &found) || CreateGenericComposite(found, item(L"it"), &whole) ||
		IMoniker_BindToObject(whole, context, NULL, &known_iid, (void **)&object) || object != (IUnknown *)&container)
		return 40;
	if (IMoniker_BindToObject(path, context, NULL, &known_iid, (void **)&object) != MK_E_CANTOPENFILE || object)
		return 41;
	/* An object that runs under a path is found by its name, and reads the rest of a longer one. */
	if (GetRunningObjectTable(0, &table) || IRunningObjectTable_Register(table, 0, (IUnknown *)&container, path, &cookie) || IMoniker_IsRunning(path, context, NULL, NULL) != S_OK ||
		IMoniker_GetTimeOfLastChange(path, context, NULL, &changed))
		return 42;
	if (MkParseDisplayName(context, L"C:\\no such folder\\document.rvn!it", &eaten, &found) || eaten != 33 || !named(found, L"C:\\no such folder\\document.rvn!it"))
		return 43;
	if (CoGetObject(L"C:\\no such folder\\document.rvn!it", NULL, &known_iid, (void **)&object) || object != (IUnknown *)&container)
		return 44;
	if (IRunningObjectTable_Revoke(table, cookie) || MkParseDisplayName(context, L"C:\\no such folder\\document.rvn", &eaten, &found) != MK_E_CANTOPENFILE || found)
		return 45;
	if (CoGetObject(L"new:{00000323-0000-0000-C000-000000000046}", NULL, &IID_IGlobalInterfaceTable, (void **)&object) || !object)
		return 46;
	if (CoGetObject(L"Elevation:Administrator!new:{00000323-0000-0000-C000-000000000046}", NULL, &known_iid, (void **)&object) || !object)
		return 47;
	if (MkParseDisplayName(context, L"clsid:00000323-0000-0000-C000-000000000046:", &eaten, &found) || eaten != 43 ||
		!named(found, L"clsid:00000323-0000-0000-C000-000000000046:") || IMoniker_BindToObject(found, context, NULL, &IID_IClassFactory, (void **)&factory))
		return 48;
	IClassFactory_Release(factory);
	return IBindCtx_Release(context) ? 49 : 0;
}

int raven_entry(void)
{
	int failed;
	CoInitialize(NULL);
	failed = composing();
	if (!failed)
		failed = comparing();
	if (!failed)
		failed = streams();
	if (!failed)
		failed = binding();
	CoUninitialize();
	return failed;
}
