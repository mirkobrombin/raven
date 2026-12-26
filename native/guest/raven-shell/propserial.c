/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: property values as the property sets of compound files hold them ([MS-OLEPS] 2.15, TypedPropertyValue): the kind,
 * then the value in little-endian order, padded to four bytes. Texts are in the code page of their set, which may be UTF-16. */
#include "shell.h"

#include <oleauto.h>

#define UTF16_PAGE 1200

/* The memory a caller gives for values. It is an object of C++, whose methods take it in a register where programs are 32 bits wide. */
#ifdef __i386__
#define METHOD __attribute__((thiscall))
#else
#define METHOD
#endif
typedef struct Allocator {
	struct {
		void *(METHOD *allocate)(struct Allocator *, ULONG);
		void (METHOD *release)(struct Allocator *, void *);
	} const *methods;
} Allocator;

static FARPROC automation(const char *name)
{
	const HMODULE library = LoadLibraryW(L"oleaut32.dll");
	return library ? GetProcAddress(library, name) : NULL;
}

/* The bytes of a value whose kind has no more than bytes; none of the others can stand in a property set. */
static ULONG plain_size(VARTYPE kind)
{
	switch (kind) {
	case VT_I1:
	case VT_UI1:
		return 1;
	case VT_I2:
	case VT_UI2:
	case VT_BOOL:
		return 2;
	case VT_I4:
	case VT_UI4:
	case VT_R4:
	case VT_INT:
	case VT_UINT:
	case VT_ERROR:
		return 4;
	case VT_I8:
	case VT_UI8:
	case VT_R8:
	case VT_CY:
	case VT_DATE:
	case VT_FILETIME:
		return 8;
	default:
		return 0;
	}
}

/* ---- reading ---- */

typedef struct {
	const BYTE *at;
	Allocator *memory;
	USHORT page;
	BOOL failed;
} Reader;

static ULONG read_number(Reader *reader)
{
	ULONG number;
	memcpy(&number, reader->at, sizeof number);
	reader->at += sizeof number;
	return number;
}

static void *take_memory(Reader *reader, SIZE_T size)
{
	void *memory = size > ULONG_MAX ? NULL : reader->memory->methods->allocate(reader->memory, size ? (ULONG)size : 1);
	if (memory)
		memset(memory, 0, size);
	else
		reader->failed = TRUE;
	return memory;
}

static void *read_bytes(Reader *reader, ULONG size)
{
	void *memory = take_memory(reader, size);
	if (memory)
		memcpy(memory, reader->at, size);
	reader->at += (size + 3) & ~3U;
	return memory;
}

/* A text of the set as a BSTR, which is freed by oleaut32.dll and so comes from there. */
static BSTR read_string(Reader *reader)
{
	BSTR (WINAPI *const make)(const WCHAR *, UINT) = (void *)automation("SysAllocStringLen");
	const ULONG size = read_number(reader);
	const char *const bytes = (const char *)reader->at;
	BSTR text = NULL;
	reader->at += (size + 3) & ~3U;
	if (make && reader->page == UTF16_PAGE) {
		text = make((const WCHAR *)bytes, size >= sizeof(WCHAR) ? size / sizeof(WCHAR) - 1 : 0);
	} else if (make) {
		const int length = size ? MultiByteToWideChar(reader->page, 0, bytes, (int)size, NULL, 0) : 1;
		if (length > 0 && (text = make(NULL, (UINT)length - 1)) && size)
			MultiByteToWideChar(reader->page, 0, bytes, (int)size, text, length);
	}
	if (!text)
		reader->failed = TRUE;
	return text;
}

/* A VT_LPSTR of a UTF-16 set comes back in the program's own page. */
static char *read_narrow(Reader *reader)
{
	const ULONG size = read_number(reader);
	const WCHAR *const wide = (const WCHAR *)reader->at;
	char *text;
	int length;
	if (reader->page != UTF16_PAGE)
		return read_bytes(reader, size);
	reader->at += (size + 3) & ~3U;
	length = WideCharToMultiByte(CP_ACP, 0, wide, (int)(size / sizeof(WCHAR)), NULL, 0, NULL, NULL);
	if ((text = take_memory(reader, (SIZE_T)length + 1)))
		WideCharToMultiByte(CP_ACP, 0, wide, (int)(size / sizeof(WCHAR)), text, length, NULL, NULL);
	return text;
}

static void read_clip(Reader *reader, CLIPDATA *clip)
{
	clip->cbSize = read_number(reader);
	clip->ulClipFmt = (LONG)read_number(reader);
	clip->pClipData = read_bytes(reader, clip->cbSize > 4 ? clip->cbSize - 4 : 0);
}

static BOOL read_value(Reader *reader, PROPVARIANT *value);

static BOOL read_vector(Reader *reader, VARTYPE kind, CAC *vector)
{
	const ULONG count = read_number(reader), size = plain_size(kind);
	vector->cElems = count;
	if (size) {
		vector->pElems = read_bytes(reader, count * size);
		return TRUE;
	}
	if (kind == VT_CLSID) {
		vector->pElems = read_bytes(reader, count * sizeof(CLSID));
		return TRUE;
	}
	if (!(vector->pElems = take_memory(reader, (SIZE_T)count * (kind == VT_VARIANT ? sizeof(PROPVARIANT) : kind == VT_CF ? sizeof(CLIPDATA) : sizeof(void *)))))
		return TRUE;
	for (ULONG at = 0; at < count && !reader->failed; ++at) {
		if (kind == VT_BSTR)
			((BSTR *)vector->pElems)[at] = read_string(reader);
		else if (kind == VT_LPSTR)
			((char **)vector->pElems)[at] = read_narrow(reader);
		else if (kind == VT_LPWSTR)
			((void **)vector->pElems)[at] = read_bytes(reader, read_number(reader) * sizeof(WCHAR));
		else if (kind == VT_CF)
			read_clip(reader, (CLIPDATA *)vector->pElems + at);
		else if (kind != VT_VARIANT || !read_value(reader, (PROPVARIANT *)vector->pElems + at))
			return FALSE;
	}
	return TRUE;
}

/* Whether the kind is one a property set can hold. The streams and storages of a set are named by a text. */
static BOOL read_value(Reader *reader, PROPVARIANT *value)
{
	const VARTYPE type = (VARTYPE)read_number(reader);
	const ULONG size = plain_size(type);
	memset(value, 0, sizeof *value);
	value->vt = type;
	if (type & VT_VECTOR)
		return read_vector(reader, type & VT_TYPEMASK, &value->cac);
	if (size) {
		memcpy(&value->lVal, reader->at, size);
		reader->at += (size + 3) & ~3U;
		return TRUE;
	}
	switch (type) {
	case VT_EMPTY:
	case VT_NULL:
		return TRUE;
	case VT_BSTR:
		value->bstrVal = read_string(reader);
		return TRUE;
	case VT_LPSTR:
		value->pszVal = read_narrow(reader);
		return TRUE;
	case VT_LPWSTR:
		value->pwszVal = read_bytes(reader, read_number(reader) * sizeof(WCHAR));
		return TRUE;
	case VT_CLSID:
		value->puuid = read_bytes(reader, sizeof(CLSID));
		return TRUE;
	case VT_BLOB:
	case VT_BLOB_OBJECT:
		value->blob.cbSize = read_number(reader);
		value->blob.pBlobData = read_bytes(reader, value->blob.cbSize);
		return TRUE;
	case VT_CF:
		if ((value->pclipdata = take_memory(reader, sizeof *value->pclipdata)))
			read_clip(reader, value->pclipdata);
		return TRUE;
	case VT_DECIMAL:
		memcpy(value, reader->at, sizeof(DECIMAL));
		value->vt = type;
		reader->at += sizeof(DECIMAL);
		return TRUE;
	case VT_STREAM:
	case VT_STORAGE:
	case VT_STREAMED_OBJECT:
	case VT_STORED_OBJECT:
		value->pszVal = read_narrow(reader);
		return TRUE;
	default:
		return FALSE;
	}
}

/* Says whether the value only names where it is: a stream or a storage of the set. */
BOOLEAN WINAPI StgConvertPropertyToVariant(const void *property, USHORT page, PROPVARIANT *value, Allocator *memory)
{
	Reader reader = {property, memory, page, FALSE};
	const BOOL known = read_value(&reader, value);
	if (!known || reader.failed) {
		const VARTYPE type = value->vt;
		memset(value, 0, sizeof *value);
		SetLastError(known ? ERROR_NOT_ENOUGH_MEMORY : ERROR_NOT_SUPPORTED);
		return type >= VT_STREAM && type <= VT_STORED_OBJECT;
	}
	return value->vt >= VT_STREAM && value->vt <= VT_STORED_OBJECT;
}

/* ---- writing ---- */

/* The bytes are counted also when there is no more room for them. */
typedef struct {
	BYTE *place;
	ULONG room, used;
	USHORT page;
} Writer;

static void put(Writer *writer, const void *bytes, ULONG size)
{
	const ULONG padded = (size + 3) & ~3U;
	if (writer->place && writer->used + padded <= writer->room) {
		memset(writer->place + writer->used, 0, padded);
		if (size)
			memcpy(writer->place + writer->used, bytes, size);
	}
	writer->used += padded;
}

static void put_number(Writer *writer, ULONG number)
{
	put(writer, &number, sizeof number);
}

static BOOL put_text(Writer *writer, const WCHAR *text, int length, UINT page)
{
	char *narrow;
	int size;
	if (page == UTF16_PAGE) {
		put_number(writer, (ULONG)(length + 1) * sizeof(WCHAR));
		put(writer, text, (ULONG)(length + 1) * sizeof(WCHAR));
		return TRUE;
	}
	size = WideCharToMultiByte(page, 0, text, length + 1, NULL, 0, NULL, NULL);
	if (size <= 0 || !(narrow = CoTaskMemAlloc((SIZE_T)size)))
		return FALSE;
	WideCharToMultiByte(page, 0, text, length + 1, narrow, size, NULL, NULL);
	put_number(writer, (ULONG)size);
	put(writer, narrow, (ULONG)size);
	CoTaskMemFree(narrow);
	return TRUE;
}

static BOOL put_string(Writer *writer, BSTR text)
{
	UINT (WINAPI *const length)(BSTR) = text ? (void *)automation("SysStringLen") : NULL;
	return put_text(writer, text ? text : L"", length ? (int)length(text) : 0, writer->page);
}

static BOOL put_narrow(Writer *writer, const char *text)
{
	const ULONG size = text ? (ULONG)lstrlenA(text) + 1 : 0;
	WCHAR *wide;
	BOOL done;
	if (writer->page != UTF16_PAGE || !text) {
		put_number(writer, size);
		put(writer, text, size);
		return TRUE;
	}
	if (!(wide = CoTaskMemAlloc(size * sizeof(WCHAR))))
		return FALSE;
	done = put_text(writer, wide, MultiByteToWideChar(CP_ACP, 0, text, (int)size, wide, (int)size) - 1, UTF16_PAGE);
	CoTaskMemFree(wide);
	return done;
}

static void put_wide(Writer *writer, const WCHAR *text)
{
	const ULONG length = text ? (ULONG)lstrlenW(text) + 1 : 0;
	put_number(writer, length);
	put(writer, text, length * sizeof(WCHAR));
}

static void put_clip(Writer *writer, const CLIPDATA *clip)
{
	put_number(writer, clip ? clip->cbSize : 4);
	put_number(writer, clip ? (ULONG)clip->ulClipFmt : 0);
	if (clip && clip->cbSize > 4)
		put(writer, clip->pClipData, clip->cbSize - 4);
}

static BOOL put_value(Writer *writer, const PROPVARIANT *value);

static BOOL put_vector(Writer *writer, VARTYPE kind, const CAC *vector)
{
	const ULONG size = kind == VT_CLSID ? sizeof(CLSID) : plain_size(kind);
	BOOL done = TRUE;
	put_number(writer, vector->cElems);
	if (size) {
		put(writer, vector->pElems, vector->cElems * size);
		return TRUE;
	}
	for (ULONG at = 0; at < vector->cElems && done; ++at) {
		if (kind == VT_BSTR)
			done = put_string(writer, ((BSTR *)vector->pElems)[at]);
		else if (kind == VT_LPSTR)
			done = put_narrow(writer, ((char **)vector->pElems)[at]);
		else if (kind == VT_LPWSTR)
			put_wide(writer, ((WCHAR **)vector->pElems)[at]);
		else if (kind == VT_CF)
			put_clip(writer, (const CLIPDATA *)vector->pElems + at);
		else
			done = kind == VT_VARIANT && put_value(writer, (const PROPVARIANT *)vector->pElems + at);
	}
	return done;
}

static BOOL put_value(Writer *writer, const PROPVARIANT *value)
{
	static const CLSID no_class;
	const ULONG size = plain_size(value->vt);
	put_number(writer, value->vt);
	if (value->vt & VT_VECTOR)
		return put_vector(writer, value->vt & VT_TYPEMASK, &value->cac);
	if (size) {
		put(writer, &value->lVal, size);
		return TRUE;
	}
	switch (value->vt) {
	case VT_EMPTY:
	case VT_NULL:
		return TRUE;
	case VT_BSTR:
		return put_string(writer, value->bstrVal);
	case VT_LPSTR:
		return put_narrow(writer, value->pszVal);
	case VT_LPWSTR:
		put_wide(writer, value->pwszVal);
		return TRUE;
	case VT_CLSID:
		put(writer, value->puuid ? value->puuid : &no_class, sizeof(CLSID));
		return TRUE;
	case VT_BLOB:
	case VT_BLOB_OBJECT:
		put_number(writer, value->blob.cbSize);
		put(writer, value->blob.pBlobData, value->blob.cbSize);
		return TRUE;
	case VT_CF:
		put_clip(writer, value->pclipdata);
		return TRUE;
	case VT_DECIMAL: {
		DECIMAL number;
		memcpy(&number, value, sizeof number);
		number.wReserved = 0;
		put(writer, &number, sizeof number);
		return TRUE;
	}
	default:
		return FALSE;
	}
}

/* Writes a value into the caller's memory, or only says how much it takes when there is none or too little. A stream or a storage of a
 * set is written by its name, which is made of the identifier of the property. */
SERIALIZEDPROPERTYVALUE *WINAPI StgConvertVariantToProperty(const PROPVARIANT *value, USHORT page, SERIALIZEDPROPERTYVALUE *property, ULONG *size, PROPID identifier, BOOLEAN reserved, ULONG *indirect)
{
	Writer writer = {(BYTE *)property, property ? *size : 0, 0, page};
	WCHAR name[16];
	BOOL done;
	if (value->vt >= VT_STREAM && value->vt <= VT_STORED_OBJECT) {
		wsprintfW(name, L"prop%lu", identifier);
		put_number(&writer, value->vt);
		done = put_text(&writer, name, lstrlenW(name), page);
		if (indirect)
			++*indirect;
	} else {
		done = put_value(&writer, value);
	}
	*size = done ? writer.used : 0;
	if (!done)
		SetLastError(ERROR_NOT_SUPPORTED);
	return done && property && writer.used <= writer.room ? property : NULL;
}
