/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the values of properties. A PROPVARIANT owns what it points to, and which kinds there are depends on whether the
 * value stands alone, in a counted vector, in a SAFEARRAY or behind a pointer. */
#define CINTERFACE
#define COBJMACROS
#include "shell.h"

#include <oleauto.h>

/* How a kind of value may be held. */
enum { ALONE = 1, VECTOR = 2, ARRAY = 4, REFERENCE = 8, EVERYWHERE = 15, AUTOMATION = ALONE | ARRAY | REFERENCE };

static const BYTE held[VT_CLSID + 1] = {
	[VT_EMPTY] = ALONE, [VT_NULL] = ALONE, [VT_I2] = EVERYWHERE, [VT_I4] = EVERYWHERE, [VT_R4] = EVERYWHERE, [VT_R8] = EVERYWHERE,
	[VT_CY] = EVERYWHERE, [VT_DATE] = EVERYWHERE, [VT_BSTR] = EVERYWHERE, [VT_DISPATCH] = AUTOMATION, [VT_ERROR] = EVERYWHERE,
	[VT_BOOL] = EVERYWHERE, [VT_VARIANT] = VECTOR | ARRAY | REFERENCE, [VT_UNKNOWN] = AUTOMATION, [VT_DECIMAL] = AUTOMATION,
	[VT_I1] = EVERYWHERE, [VT_UI1] = EVERYWHERE, [VT_UI2] = EVERYWHERE, [VT_UI4] = EVERYWHERE, [VT_I8] = EVERYWHERE,
	[VT_UI8] = EVERYWHERE, [VT_INT] = AUTOMATION, [VT_UINT] = AUTOMATION, [VT_LPSTR] = ALONE | VECTOR, [VT_LPWSTR] = ALONE | VECTOR,
	[VT_FILETIME] = ALONE | VECTOR, [VT_BLOB] = ALONE, [VT_STREAM] = ALONE, [VT_STORAGE] = ALONE, [VT_STREAMED_OBJECT] = ALONE,
	[VT_STORED_OBJECT] = ALONE, [VT_BLOB_OBJECT] = ALONE, [VT_CF] = ALONE | VECTOR, [VT_CLSID] = ALONE | VECTOR,
};

static BOOL is_kind(VARTYPE type)
{
	const VARTYPE kind = type & VT_TYPEMASK;
	const int way = type & VT_BYREF ? REFERENCE : type & VT_ARRAY ? ARRAY : type & VT_VECTOR ? VECTOR : ALONE;
	return kind <= VT_CLSID && !(type & 0x8000) && (held[kind] & way);
}

/* The size of one element of a vector. */
static SIZE_T element_size(VARTYPE kind)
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
	case VT_ERROR:
		return 4;
	case VT_I8:
	case VT_UI8:
	case VT_R8:
	case VT_CY:
	case VT_DATE:
	case VT_FILETIME:
		return 8;
	case VT_CLSID:
		return sizeof(CLSID);
	case VT_CF:
		return sizeof(CLIPDATA);
	case VT_VARIANT:
		return sizeof(PROPVARIANT);
	case VT_BSTR:
	case VT_LPSTR:
	case VT_LPWSTR:
		return sizeof(void *);
	default:
		return 0;
	}
}

/* ---- the calls of oleaut32.dll, which is loaded with the first value that needs it ---- */

static FARPROC automation(const char *name)
{
	const HMODULE library = LoadLibraryW(L"oleaut32.dll");
	return library ? GetProcAddress(library, name) : NULL;
}

static void free_string(BSTR text)
{
	void (WINAPI *const call)(BSTR) = text ? (void *)automation("SysFreeString") : NULL;
	if (call)
		call(text);
}

static BSTR make_string(const WCHAR *text)
{
	BSTR (WINAPI *const call)(const WCHAR *) = (void *)automation("SysAllocString");
	return call ? call(text) : NULL;
}

/* A copy of memory from the task allocator; NULL stays NULL. */
static BOOL task_copy(void *place, const void *source, SIZE_T size)
{
	void *copy = NULL;
	if (source && (copy = CoTaskMemAlloc(size ? size : 1)))
		memcpy(copy, source, size);
	memcpy(place, &copy, sizeof copy);
	return copy || !source;
}

/* ---- the end of a value ---- */

static void drop_element(VARTYPE kind, void *element)
{
	switch (kind) {
	case VT_BSTR:
		free_string(*(BSTR *)element);
		break;
	case VT_LPSTR:
	case VT_LPWSTR:
		CoTaskMemFree(*(void **)element);
		break;
	case VT_CF:
		CoTaskMemFree(((CLIPDATA *)element)->pClipData);
		break;
	case VT_VARIANT:
		PropVariantClear(element);
		break;
	default:
		break;
	}
}

static void drop_vector(VARTYPE kind, CAC *vector)
{
	const SIZE_T size = element_size(kind);
	if (!vector->pElems)
		return;
	for (ULONG at = 0; at < vector->cElems; ++at)
		drop_element(kind, vector->pElems + at * size);
	CoTaskMemFree(vector->pElems);
}

/* Frees what a value owns and empties it, also when its kind is none there is. */
HRESULT WINAPI PropVariantClear(PROPVARIANT *value)
{
	HRESULT status = S_OK;
	if (!value)
		return S_OK;
	if (!is_kind(value->vt)) {
		status = STG_E_INVALIDPARAMETER;
	} else if (value->vt & VT_BYREF) {
		/* What a pointer leads to belongs to somebody else. */
	} else if (value->vt & VT_ARRAY) {
		HRESULT (WINAPI *const destroy)(SAFEARRAY *) = value->parray ? (void *)automation("SafeArrayDestroy") : NULL;
		if (destroy)
			destroy(value->parray);
	} else if (value->vt & VT_VECTOR) {
		drop_vector(value->vt & VT_TYPEMASK, &value->cac);
	} else {
		switch (value->vt) {
		case VT_BSTR:
			free_string(value->bstrVal);
			break;
		case VT_LPSTR:
		case VT_LPWSTR:
		case VT_CLSID:
			CoTaskMemFree(value->pwszVal);
			break;
		case VT_BLOB:
		case VT_BLOB_OBJECT:
			CoTaskMemFree(value->blob.pBlobData);
			break;
		case VT_CF:
			if (value->pclipdata)
				CoTaskMemFree(value->pclipdata->pClipData);
			CoTaskMemFree(value->pclipdata);
			break;
		case VT_UNKNOWN:
		case VT_DISPATCH:
		case VT_STREAM:
		case VT_STREAMED_OBJECT:
		case VT_STORAGE:
		case VT_STORED_OBJECT:
			if (value->punkVal)
				IUnknown_Release(value->punkVal);
			break;
		default:
			break;
		}
	}
	memset(value, 0, sizeof *value);
	return status;
}

/* Empties every value of an array, and says whether one was of no known kind. */
HRESULT WINAPI FreePropVariantArray(ULONG count, PROPVARIANT *values)
{
	HRESULT status = S_OK;
	if (count && !values)
		return E_INVALIDARG;
	for (ULONG at = 0; at < count; ++at)
		if (FAILED(PropVariantClear(&values[at])))
			status = STG_E_INVALIDPARAMETER;
	return status;
}

/* ---- the copy of a value ---- */

/* The size of the data behind a clipboard format, whose own size counts the format too. */
static SIZE_T clip_size(const CLIPDATA *clip)
{
	return clip->cbSize > sizeof clip->ulClipFmt ? clip->cbSize - sizeof clip->ulClipFmt : 0;
}

/* The element is a plain copy of the source yet, whose pointers are not its own. */
static BOOL own_element(VARTYPE kind, void *element, const void *source)
{
	const void *text = *(void *const *)source;
	switch (kind) {
	case VT_BSTR:
		return !text || (*(BSTR *)element = make_string(text));
	case VT_LPSTR:
		return task_copy(element, text, text ? lstrlenA(text) + 1 : 0);
	case VT_LPWSTR:
		return task_copy(element, text, text ? (lstrlenW(text) + 1) * sizeof(WCHAR) : 0);
	case VT_CF:
		return task_copy(&((CLIPDATA *)element)->pClipData, ((const CLIPDATA *)source)->pClipData, clip_size(source));
	case VT_VARIANT:
		return SUCCEEDED(PropVariantCopy(element, source));
	default:
		return TRUE;
	}
}

static BOOL copy_vector(VARTYPE kind, CAC *target, const CAC *source)
{
	const SIZE_T size = element_size(kind);
	ULONG at;
	if (!task_copy(&target->pElems, source->pElems, source->cElems * size))
		return FALSE;
	for (at = 0; target->pElems && at < source->cElems; ++at)
		if (!own_element(kind, target->pElems + at * size, source->pElems + at * size)) {
			/* Only those before the one that failed are copies. */
			target->cElems = at;
			drop_vector(kind, target);
			return FALSE;
		}
	return TRUE;
}

static BOOL copy_array(SAFEARRAY **target, SAFEARRAY *source)
{
	HRESULT (WINAPI *const copy)(SAFEARRAY *, SAFEARRAY **) = source ? (void *)automation("SafeArrayCopy") : NULL;
	return !source || (copy && SUCCEEDED(copy(source, target)));
}

static BOOL copy_clip(CLIPDATA **target, const CLIPDATA *source)
{
	if (!task_copy(target, source, sizeof *source))
		return FALSE;
	if (!source || task_copy(&(*target)->pClipData, source->pClipData, clip_size(source)))
		return TRUE;
	CoTaskMemFree(*target);
	return FALSE;
}

/* Copies a value with what it owns: texts, vectors and arrays are made again, objects are referenced once more. The target is left as it
 * is when the value is of no known kind. */
HRESULT WINAPI PropVariantCopy(PROPVARIANT *target, const PROPVARIANT *source)
{
	PROPVARIANT made;
	BOOL copied = TRUE;
	if (!target || !source)
		return E_INVALIDARG;
	if (!is_kind(source->vt))
		return DISP_E_BADVARTYPE;
	made = *source;
	if (source->vt & VT_BYREF) {
		/* The copy leads to the same place. */
	} else if (source->vt & VT_ARRAY) {
		copied = copy_array(&made.parray, source->parray);
	} else if (source->vt & VT_VECTOR) {
		copied = copy_vector(source->vt & VT_TYPEMASK, &made.cac, &source->cac);
	} else {
		switch (source->vt) {
		case VT_BSTR:
		case VT_LPSTR:
		case VT_LPWSTR:
			copied = own_element(source->vt, &made.pwszVal, &source->pwszVal);
			break;
		case VT_CLSID:
			copied = task_copy(&made.puuid, source->puuid, sizeof(CLSID));
			break;
		case VT_BLOB:
		case VT_BLOB_OBJECT:
			copied = task_copy(&made.blob.pBlobData, source->blob.pBlobData, source->blob.cbSize);
			break;
		case VT_CF:
			copied = copy_clip(&made.pclipdata, source->pclipdata);
			break;
		case VT_UNKNOWN:
		case VT_DISPATCH:
		case VT_STREAM:
		case VT_STREAMED_OBJECT:
		case VT_STORAGE:
		case VT_STORED_OBJECT:
			if (source->punkVal)
				IUnknown_AddRef(source->punkVal);
			break;
		default:
			break;
		}
	}
	if (!copied)
		return E_OUTOFMEMORY;
	*target = made;
	return S_OK;
}
