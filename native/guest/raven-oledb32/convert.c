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
