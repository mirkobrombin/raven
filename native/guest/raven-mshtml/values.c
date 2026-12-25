/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshtml component: memory, text and variants. */
#include "page.h"

void *allocate(size_t size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }

void *resize(void *block, size_t size)
{
	return block ? HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, block, size) : allocate(size);
}

void release_memory(void *block)
{
	if (block)
		HeapFree(GetProcessHeap(), 0, block);
}

WCHAR *copy_part(const WCHAR *from, int length)
{
	WCHAR *const made = allocate((length + 1) * sizeof(WCHAR));
	if (made && length)
		CopyMemory(made, from, length * sizeof(WCHAR));
	return made;
}

WCHAR *copy_text(const WCHAR *from) { return from ? copy_part(from, lstrlenW(from)) : NULL; }

char *narrow(const WCHAR *text, int length)
{
	const int whole = length < 0 ? lstrlenW(text) : length, size = whole ? WideCharToMultiByte(CP_UTF8, 0, text, whole, NULL, 0, NULL, NULL) : 0;
	char *const made = allocate(size + 1);
	if (made && size)
		WideCharToMultiByte(CP_UTF8, 0, text, whole, made, size, NULL, NULL);
	return made;
}

WCHAR *widen(const char *text, int length, UINT page)
{
	const int whole = length < 0 ? lstrlenA(text) : length, size = whole ? MultiByteToWideChar(page, 0, text, whole, NULL, 0) : 0;
	WCHAR *const made = allocate((size + 1) * sizeof(WCHAR));
	if (made && size)
		MultiByteToWideChar(page, 0, text, whole, made, size);
	return made;
}

/* ---- text that grows ---- */

void add_part(builder *into, const WCHAR *text, int length)
{
	if (length <= 0)
		return;
	if (into->length + length >= into->room) {
		const int room = (into->length + length + 64) * 2;
		WCHAR *const grown = resize(into->text, room * sizeof(WCHAR));
		if (!grown)
			return;
		into->text = grown;
		into->room = room;
	}
	CopyMemory(into->text + into->length, text, length * sizeof(WCHAR));
	into->length += length;
	into->text[into->length] = 0;
}

void add_text(builder *into, const WCHAR *text)
{
	if (text)
		add_part(into, text, lstrlenW(text));
}

void add_char(builder *into, WCHAR one) { add_part(into, &one, 1); }

BSTR take_string(builder *from)
{
	const BSTR made = SysAllocStringLen(from->text ? from->text : L"", from->length);
	release_memory(from->text);
	ZeroMemory(from, sizeof *from);
	return made;
}

/* ---- variants ---- */

HRESULT give_text(VARIANT *out, const WCHAR *text)
{
	out->vt = VT_BSTR;
	out->bstrVal = text ? SysAllocString(text) : NULL;
	return text && !out->bstrVal ? E_OUTOFMEMORY : S_OK;
}

HRESULT give_number(VARIANT *out, LONG value)
{
	out->vt = VT_I4;
	out->lVal = value;
	return S_OK;
}

HRESULT give_flag(VARIANT *out, BOOL value)
{
	out->vt = VT_BOOL;
	out->boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
	return S_OK;
}

HRESULT give_object(VARIANT *out, object *made)
{
	/* A script tells no object from null, and an interface gives either as no pointer. */
	out->vt = made ? VT_DISPATCH : VT_NULL;
	out->pdispVal = made ? object_dispatch(made) : NULL;
	return S_OK;
}

HRESULT give_shared(VARIANT *out, object *kept)
{
	if (kept)
		object_add(kept);
	return give_object(out, kept);
}

BSTR text_of(const VARIANT *value)
{
	VARIANT made;
	VariantInit(&made);
	if (value->vt == VT_NULL)
		return SysAllocString(L"null");
	if (value->vt == VT_BOOL)
		return SysAllocString(value->boolVal ? L"true" : L"false");
	if (value->vt == VT_EMPTY || value->vt == VT_ERROR || FAILED(VariantChangeType(&made, (VARIANT *)value, VARIANT_NOUSEROVERRIDE, VT_BSTR)))
		return SysAllocString(L"");
	return made.bstrVal ? made.bstrVal : SysAllocString(L"");
}

LONG number_of(const VARIANT *value, LONG otherwise)
{
	VARIANT made;
	VariantInit(&made);
	if (value->vt == VT_I4)
		return value->lVal;
	if (value->vt == VT_BOOL)
		return value->boolVal != 0;
	if (value->vt == VT_BSTR) {
		/* The number a length such as "12px" begins with. */
		const WCHAR *text = value->bstrVal ? value->bstrVal : L"";
		while (*text == ' ')
			++text;
		return (*text >= '0' && *text <= '9') || ((*text == '-' || *text == '+') && text[1] >= '0' && text[1] <= '9') ? StrToIntW(text) : otherwise;
	}
	if (value->vt == VT_EMPTY || value->vt == VT_NULL || value->vt == VT_ERROR || FAILED(VariantChangeType(&made, (VARIANT *)value, 0, VT_I4)))
		return otherwise;
	return made.lVal;
}

BOOL flag_of(const VARIANT *value)
{
	switch (value->vt) {
	case VT_BOOL: return value->boolVal != 0;
	case VT_BSTR: return value->bstrVal && *value->bstrVal;
	case VT_DISPATCH: case VT_UNKNOWN: return value->punkVal != NULL;
	case VT_EMPTY: case VT_NULL: case VT_ERROR: return FALSE;
	default: return number_of(value, 0) != 0;
	}
}

IDispatch *dispatch_of(const VARIANT *value)
{
	if (value->vt == (VT_BYREF | VT_DISPATCH))
		return *value->ppdispVal;
	return value->vt == VT_DISPATCH ? value->pdispVal : NULL;
}

BOOL is_missing(const VARIANT *args, int count, int index)
{
	return index >= count || args[index].vt == VT_EMPTY || args[index].vt == VT_ERROR;
}
