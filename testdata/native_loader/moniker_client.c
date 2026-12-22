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
