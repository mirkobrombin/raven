/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven oledb32 component: the conversion library (IDataConvert), which turns a value of any type of OLE DB into any other. A value is taken
 * into a VARIANT, a point in time or a 128-bit number, and put into the type that is wanted from there. */
#include "data.h"
#include <msdadc.h>

/* Numbers in texts of a database look alike everywhere. */
#define NEUTRAL MAKELCID(MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), SORT_DEFAULT)

typedef enum { AS_VARIANT, AS_MOMENT, AS_NUMERIC, AS_BYTES, AS_GUID } shape;

typedef struct {
	shape kind;
	VARIANT variant;
	DBTIMESTAMP moment;
	BOOL has_date, has_time;
	DB_NUMERIC numeric;
	GUID guid;
	const BYTE *bytes;
	DBLENGTH length;
} taken;

static BOOL is_fixed_variant(DBTYPE type)
{
	return (type >= DBTYPE_I2 && type <= DBTYPE_DATE) || type == DBTYPE_ERROR || type == DBTYPE_BOOL || (type >= DBTYPE_I1 && type <= DBTYPE_UI8);
}

static DBLENGTH fixed_size(DBTYPE type)
{
	switch (type) {
	case DBTYPE_I1: case DBTYPE_UI1:
		return 1;
	case DBTYPE_I2: case DBTYPE_UI2: case DBTYPE_BOOL:
		return 2;
	case DBTYPE_I4: case DBTYPE_UI4: case DBTYPE_R4: case DBTYPE_ERROR:
		return 4;
	case DBTYPE_I8: case DBTYPE_UI8: case DBTYPE_R8: case DBTYPE_CY: case DBTYPE_DATE: case DBTYPE_FILETIME:
		return 8;
	case DBTYPE_GUID: case DBTYPE_DECIMAL: case DBTYPE_DBTIMESTAMP:
		return 16;
	case DBTYPE_VARIANT:
		return sizeof(VARIANT);
	case DBTYPE_NUMERIC:
		return sizeof(DB_NUMERIC);
	case DBTYPE_DBDATE:
		return sizeof(DBDATE);
	case DBTYPE_DBTIME:
		return sizeof(DBTIME);
	case DBTYPE_BSTR: case DBTYPE_IUNKNOWN: case DBTYPE_IDISPATCH:
		return sizeof(void *);
	}
	return 0;
}

/* A text of the program becomes a BSTR of the library's own. */
static HRESULT take_text(const void *text, DBLENGTH bytes, BOOL wide, BOOL terminated, taken *out)
{
	V_VT(&out->variant) = VT_BSTR;
	if (wide) {
		V_BSTR(&out->variant) = SysAllocStringLen(text, terminated ? (UINT)lstrlenW(text) : (UINT)(bytes / sizeof(WCHAR)));
	} else {
		const int length = terminated ? lstrlenA(text) : (int)bytes;
		const int letters = length ? MultiByteToWideChar(CP_ACP, 0, text, length, NULL, 0) : 0;
		if ((V_BSTR(&out->variant) = SysAllocStringLen(NULL, letters)) && letters)
			MultiByteToWideChar(CP_ACP, 0, text, length, V_BSTR(&out->variant), letters);
	}
	return V_BSTR(&out->variant) ? S_OK : E_OUTOFMEMORY;
}

/* A VARIANT may hold bytes and big numbers, which have shapes of their own. */
static HRESULT take_variant(VARIANT *value, taken *out)
{
	HRESULT status = VariantCopyInd(&out->variant, value);
	if (FAILED(status))
		return status;
	if (V_VT(&out->variant) == (VT_ARRAY | VT_UI1)) {
		LONG first, last;
		SAFEARRAY *const array = V_ARRAY(&out->variant);
		if (FAILED(SafeArrayGetLBound(array, 1, &first)) || FAILED(SafeArrayGetUBound(array, 1, &last)))
			return DB_E_UNSUPPORTEDCONVERSION;
		out->kind = AS_BYTES;
		out->bytes = array->pvData;
		out->length = last - first + 1;
	} else if (V_VT(&out->variant) == VT_DATE) {
		out->kind = AS_MOMENT;
		out->has_date = out->has_time = TRUE;
		if (!date_to_moment(V_DATE(&out->variant), &out->moment))
			return DB_E_DATAOVERFLOW;
	}
	return S_OK;
}

static HRESULT take(DBTYPE type, void *source, DBLENGTH length, BOOL terminated, taken *out)
{
	const DBTYPE base = type & ~DBTYPE_BYREF;
	ZeroMemory(out, sizeof *out);
	if (type & DBTYPE_BYREF)
		source = *(void **)source;
	if (!source)
		return E_INVALIDARG;
	if (is_fixed_variant(base) && base != DBTYPE_DATE) {
		V_VT(&out->variant) = base;
		CopyMemory(&V_UI1(&out->variant), source, (size_t)fixed_size(base));
		return S_OK;
	}
	switch (base) {
	case DBTYPE_DATE:
		out->kind = AS_MOMENT;
		out->has_date = out->has_time = TRUE;
		return date_to_moment(*(DATE *)source, &out->moment) ? S_OK : DB_E_DATAOVERFLOW;
	case DBTYPE_DECIMAL:
		CopyMemory(&out->variant, source, sizeof(DECIMAL));
		V_VT(&out->variant) = VT_DECIMAL;
		return S_OK;
	case DBTYPE_BSTR:
		V_VT(&out->variant) = VT_BSTR;
		V_BSTR(&out->variant) = SysAllocStringLen(*(BSTR *)source, SysStringLen(*(BSTR *)source));
		return V_BSTR(&out->variant) ? S_OK : E_OUTOFMEMORY;
	case DBTYPE_VARIANT:
		return take_variant(source, out);
	case DBTYPE_IUNKNOWN: case DBTYPE_IDISPATCH:
		V_VT(&out->variant) = base;
		if ((V_UNKNOWN(&out->variant) = *(IUnknown **)source))
			IUnknown_AddRef(V_UNKNOWN(&out->variant));
		return S_OK;
	case DBTYPE_STR: case DBTYPE_WSTR:
		return take_text(source, length, base == DBTYPE_WSTR, terminated, out);
	case DBTYPE_BYTES:
		out->kind = AS_BYTES;
		out->bytes = source;
		out->length = length;
		return S_OK;
	case DBTYPE_GUID:
		out->kind = AS_GUID;
		out->guid = *(GUID *)source;
		return S_OK;
	case DBTYPE_NUMERIC:
		out->kind = AS_NUMERIC;
		out->numeric = *(DB_NUMERIC *)source;
		return S_OK;
	case DBTYPE_VARNUMERIC: {
		const DB_VARNUMERIC *const given = source;
		const DBLENGTH digits = length - FIELD_OFFSET(DB_VARNUMERIC, val);
		if (length < FIELD_OFFSET(DB_VARNUMERIC, val) || digits > 16 || given->scale < 0)
			return DB_E_DATAOVERFLOW;
		out->kind = AS_NUMERIC;
		out->numeric.precision = given->precision;
		out->numeric.scale = (BYTE)given->scale;
		out->numeric.sign = given->sign;
		CopyMemory(out->numeric.val, given->val, (size_t)digits);
		return S_OK;
	}
	case DBTYPE_DBDATE: {
		const DBDATE *const date = source;
		out->kind = AS_MOMENT;
		out->has_date = TRUE;
		out->moment = (DBTIMESTAMP){date->year, date->month, date->day, 0, 0, 0, 0};
		return S_OK;
	}
	case DBTYPE_DBTIME: {
		const DBTIME *const time = source;
		out->kind = AS_MOMENT;
		out->has_time = TRUE;
		out->moment = (DBTIMESTAMP){1899, 12, 30, time->hour, time->minute, time->second, 0};
		return S_OK;
	}
	case DBTYPE_DBTIMESTAMP:
		out->kind = AS_MOMENT;
		out->has_date = out->has_time = TRUE;
		out->moment = *(DBTIMESTAMP *)source;
		return S_OK;
	case DBTYPE_FILETIME: {
		SYSTEMTIME time;
		if (!FileTimeToSystemTime(source, &time))
			return DB_E_DATAOVERFLOW;
		out->kind = AS_MOMENT;
		out->has_date = out->has_time = TRUE;
		out->moment = (DBTIMESTAMP){(SHORT)time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute, time.wSecond,
			(*(ULONGLONG *)source % 10000000) * 100};
		return S_OK;
	}
	}
	return DB_E_UNSUPPORTEDCONVERSION;
}

static DBSTATUS status_of(HRESULT status)
{
	return status == DISP_E_OVERFLOW ? DBSTATUS_E_DATAOVERFLOW : DBSTATUS_E_CANTCONVERTVALUE;
}
