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

/* The value as a BSTR of the caller's. */
static DBSTATUS as_text(const taken *value, BSTR *out)
{
	static const WCHAR digits[] = L"0123456789ABCDEF";
	WCHAR text[64];
	DBLENGTH index;
	*out = NULL;
	switch (value->kind) {
	case AS_MOMENT:
		moment_to_text(&value->moment, value->has_date, value->has_time, text);
		break;
	case AS_NUMERIC:
		numeric_to_text(&value->numeric, text);
		break;
	case AS_GUID:
		StringFromGUID2(&value->guid, text, ARRAYSIZE(text));
		break;
	case AS_BYTES:
		if (!(*out = SysAllocStringLen(NULL, (UINT)value->length * 2)))
			return DBSTATUS_E_CANTCREATE;
		for (index = 0; index < value->length; ++index) {
			(*out)[2 * index] = digits[value->bytes[index] >> 4];
			(*out)[2 * index + 1] = digits[value->bytes[index] & 15];
		}
		return DBSTATUS_S_OK;
	case AS_VARIANT: {
		VARIANT made;
		HRESULT status;
		VariantInit(&made);
		status = VariantChangeTypeEx(&made, (VARIANT *)&value->variant, NEUTRAL, VARIANT_NOUSEROVERRIDE, VT_BSTR);
		if (FAILED(status))
			return status_of(status);
		*out = V_BSTR(&made);
		return DBSTATUS_S_OK;
	}
	}
	*out = SysAllocString(text);
	return *out ? DBSTATUS_S_OK : DBSTATUS_E_CANTCREATE;
}

/* The value as a VARIANT of the type its shape has in Automation. */
static DBSTATUS as_variant(const taken *value, VARIANT *out)
{
	WCHAR text[64];
	VariantInit(out);
	switch (value->kind) {
	case AS_VARIANT:
		return SUCCEEDED(VariantCopy(out, (VARIANT *)&value->variant)) ? DBSTATUS_S_OK : DBSTATUS_E_CANTCREATE;
	case AS_MOMENT:
		V_VT(out) = VT_DATE;
		return moment_to_date(&value->moment, &V_DATE(out)) ? DBSTATUS_S_OK : DBSTATUS_E_DATAOVERFLOW;
	case AS_NUMERIC: {
		HRESULT status;
		numeric_to_text(&value->numeric, text);
		status = VarDecFromStr(text, NEUTRAL, LOCALE_NOUSEROVERRIDE, &V_DECIMAL(out));
		if (FAILED(status))
			return status_of(status);
		V_VT(out) = VT_DECIMAL;
		return DBSTATUS_S_OK;
	}
	case AS_GUID:
		StringFromGUID2(&value->guid, text, ARRAYSIZE(text));
		V_VT(out) = VT_BSTR;
		return (V_BSTR(out) = SysAllocString(text)) ? DBSTATUS_S_OK : DBSTATUS_E_CANTCREATE;
	case AS_BYTES:
		if (!(V_ARRAY(out) = SafeArrayCreateVector(VT_UI1, 0, (ULONG)value->length)))
			return DBSTATUS_E_CANTCREATE;
		V_VT(out) = VT_ARRAY | VT_UI1;
		CopyMemory(V_ARRAY(out)->pvData, value->bytes, (size_t)value->length);
		return DBSTATUS_S_OK;
	}
	return DBSTATUS_E_CANTCONVERTVALUE;
}

static BOOL as_moment(const taken *value, DBTIMESTAMP *out)
{
	VARIANT made;
	if (value->kind == AS_MOMENT) {
		*out = value->moment;
		return TRUE;
	}
	if (value->kind != AS_VARIANT)
		return FALSE;
	if (V_VT(&value->variant) == VT_BSTR)
		return text_to_moment(V_BSTR(&value->variant) ? V_BSTR(&value->variant) : L"", out);
	VariantInit(&made);
	return SUCCEEDED(VariantChangeTypeEx(&made, (VARIANT *)&value->variant, NEUTRAL, 0, VT_DATE)) && date_to_moment(V_DATE(&made), out);
}

/* where a value of varying length goes */

typedef struct {
	void *place;
	DBLENGTH room, *length;
	BOOL by_reference;
} target;

/* `bytes` counts no terminator, which takes `end` bytes more and has to fit. Without a place only the length is told. */
static DBSTATUS put_bytes(const target *to, const void *data, DBLENGTH bytes, DBLENGTH end)
{
	DBLENGTH fits = bytes;
	BYTE *place = to->place;
	if (to->length)
		*to->length = bytes;
	if (!place)
		return DBSTATUS_S_OK;
	if (to->by_reference) {
		if (!(place = CoTaskMemAlloc((SIZE_T)(bytes + end + 1))))
			return DBSTATUS_E_CANTCREATE;
		*(void **)to->place = place;
	} else if (bytes + end > to->room) {
		fits = to->room < end ? 0 : (to->room - end) / max(end, 1) * max(end, 1);
	}
	CopyMemory(place, data, (size_t)fits);
	if (to->by_reference || to->room >= end)
		ZeroMemory(place + fits, (size_t)end);
	return fits < bytes ? DBSTATUS_S_TRUNCATED : DBSTATUS_S_OK;
}

static DBSTATUS put_narrow(const target *to, const WCHAR *text, int letters)
{
	const int bytes = letters ? WideCharToMultiByte(CP_ACP, 0, text, letters, NULL, 0, NULL, NULL) : 0;
	char *const made = allocate(bytes + 1);
	DBSTATUS status = DBSTATUS_E_CANTCREATE;
	if (made) {
		WideCharToMultiByte(CP_ACP, 0, text, letters, made, bytes, NULL, NULL);
		status = put_bytes(to, made, bytes, 1);
	}
	release_memory(made);
	return status;
}

static int hex_digit(WCHAR letter)
{
	return letter >= '0' && letter <= '9' ? letter - '0' : letter >= 'A' && letter <= 'F' ? letter - 'A' + 10 : letter >= 'a' && letter <= 'f' ?
		letter - 'a' + 10 : -1;
}

/* A text stands for the bytes its digits write, "0x" before them or not. */
static DBSTATUS put_binary(const target *to, const taken *value)
{
	const WCHAR *text;
	BYTE *made;
	DBSTATUS status;
	int count, index;
	if (value->kind == AS_BYTES)
		return put_bytes(to, value->bytes, value->length, 0);
	if (value->kind == AS_GUID)
		return put_bytes(to, &value->guid, sizeof value->guid, 0);
	if (value->kind != AS_VARIANT)
		return DBSTATUS_E_CANTCONVERTVALUE;
	if (V_VT(&value->variant) != VT_BSTR)
		return is_fixed_variant(V_VT(&value->variant)) ? put_bytes(to, &V_UI1(&value->variant), fixed_size(V_VT(&value->variant)), 0) :
			DBSTATUS_E_CANTCONVERTVALUE;
	text = V_BSTR(&value->variant) ? V_BSTR(&value->variant) : L"";
	if (*text == '0' && (text[1] == 'x' || text[1] == 'X'))
		text += 2;
	count = lstrlenW(text);
	if (count & 1)
		return DBSTATUS_E_CANTCONVERTVALUE;
	if (!(made = allocate(count / 2 + 1)))
		return DBSTATUS_E_CANTCREATE;
	for (index = 0; index < count; index += 2) {
		const int high = hex_digit(text[index]), low = hex_digit(text[index + 1]);
		if (high < 0 || low < 0)
			break;
		made[index / 2] = (BYTE)(high << 4 | low);
	}
	status = index < count ? DBSTATUS_E_CANTCONVERTVALUE : put_bytes(to, made, count / 2, 0);
	release_memory(made);
	return status;
}

/* Numbers and what else has a VARTYPE. */
static DBSTATUS put_simple(const target *to, const taken *value, DBTYPE type)
{
	VARIANT whole, made;
	DBSTATUS status = as_variant(value, &whole);
	HRESULT changed;
	VariantInit(&made);
	if (status != DBSTATUS_S_OK)
		return status;
	changed = VariantChangeTypeEx(&made, &whole, NEUTRAL, VARIANT_NOUSEROVERRIDE, type);
	/* "12.0" is a number of a database, and an integer may be asked for. */
	if (FAILED(changed) && V_VT(&whole) == VT_BSTR && SUCCEEDED(VariantChangeTypeEx(&whole, &whole, NEUTRAL, VARIANT_NOUSEROVERRIDE, VT_R8)))
		changed = VariantChangeTypeEx(&made, &whole, NEUTRAL, VARIANT_NOUSEROVERRIDE, type);
	VariantClear(&whole);
	if (FAILED(changed))
		return status_of(changed);
	if (to->length)
		*to->length = fixed_size(type);
	if (!to->place)
		VariantClear(&made);
	else if (type == DBTYPE_DECIMAL) {
		CopyMemory(to->place, &V_DECIMAL(&made), sizeof(DECIMAL));
		((DECIMAL *)to->place)->wReserved = 0;
	} else
		CopyMemory(to->place, &V_UI1(&made), (size_t)fixed_size(type));
	return DBSTATUS_S_OK;
}

static DBSTATUS put(const target *to, const taken *value, DBTYPE type, BYTE precision, BYTE scale)
{
	DBTIMESTAMP moment;
	DBSTATUS status;
	BSTR text;
	switch (type) {
	case DBTYPE_WSTR: case DBTYPE_STR: case DBTYPE_BSTR: case DBTYPE_NUMERIC:
		if (type == DBTYPE_NUMERIC && value->kind == AS_NUMERIC && (!precision || value->numeric.scale == scale)) {
			if (to->length)
				*to->length = sizeof(DB_NUMERIC);
			if (to->place)
				*(DB_NUMERIC *)to->place = value->numeric;
			return DBSTATUS_S_OK;
		}
		status = as_text(value, &text);
		if (status != DBSTATUS_S_OK)
			return status;
		if (type == DBTYPE_WSTR) {
			status = put_bytes(to, text, SysStringByteLen(text), sizeof(WCHAR));
		} else if (type == DBTYPE_STR) {
			status = put_narrow(to, text, (int)SysStringLen(text));
		} else if (type == DBTYPE_NUMERIC) {
			DB_NUMERIC number;
			status = text_to_numeric(text, precision, scale, &number);
			if (to->length)
				*to->length = sizeof number;
			if (to->place && (status == DBSTATUS_S_OK || status == DBSTATUS_S_TRUNCATED))
				*(DB_NUMERIC *)to->place = number;
		} else {
			if (to->length)
				*to->length = sizeof(BSTR);
			if (to->place) {
				*(BSTR *)to->place = text;
				return status;
			}
		}
		SysFreeString(text);
		return status;
	case DBTYPE_BYTES:
		return put_binary(to, value);
	case DBTYPE_VARIANT: {
		VARIANT made;
		if (to->length)
			*to->length = sizeof made;
		status = as_variant(value, &made);
		if (to->place && status == DBSTATUS_S_OK)
			*(VARIANT *)to->place = made;
		else
			VariantClear(&made);
		return status;
	}
	case DBTYPE_GUID: {
		GUID guid = value->guid;
		if (value->kind == AS_BYTES && value->length == sizeof guid)
			guid = *(const GUID *)value->bytes;
		else if (value->kind == AS_VARIANT && V_VT(&value->variant) == VT_BSTR && V_BSTR(&value->variant)) {
			WCHAR braced[40];
			const BOOL bare = *V_BSTR(&value->variant) != '{';
			if (SysStringLen(V_BSTR(&value->variant)) != (bare ? 36u : 38u))
				return DBSTATUS_E_CANTCONVERTVALUE;
			wsprintfW(braced, bare ? L"{%s}" : L"%s", V_BSTR(&value->variant));
			if (FAILED(CLSIDFromString(braced, &guid)))
				return DBSTATUS_E_CANTCONVERTVALUE;
		} else if (value->kind != AS_GUID)
			return DBSTATUS_E_CANTCONVERTVALUE;
		return put_bytes(to->place ? &(target){to->place, sizeof guid, to->length, FALSE} : to, &guid, sizeof guid, 0);
	}
	case DBTYPE_DBDATE: case DBTYPE_DBTIME: case DBTYPE_DBTIMESTAMP: case DBTYPE_FILETIME:
		if (!as_moment(value, &moment))
			return DBSTATUS_E_CANTCONVERTVALUE;
		if (to->length)
			*to->length = fixed_size(type);
		if (!to->place)
			return DBSTATUS_S_OK;
		if (type == DBTYPE_DBTIMESTAMP) {
			*(DBTIMESTAMP *)to->place = moment;
		} else if (type == DBTYPE_DBDATE) {
			*(DBDATE *)to->place = (DBDATE){moment.year, moment.month, moment.day};
			return value->kind == AS_MOMENT && (moment.hour || moment.minute || moment.second || moment.fraction) ? DBSTATUS_S_TRUNCATED : DBSTATUS_S_OK;
		} else if (type == DBTYPE_DBTIME) {
			*(DBTIME *)to->place = (DBTIME){moment.hour, moment.minute, moment.second};
		} else {
			const SYSTEMTIME time = {(WORD)moment.year, moment.month, 0, moment.day, moment.hour, moment.minute, moment.second, 0};
			if (!SystemTimeToFileTime(&time, to->place))
				return DBSTATUS_E_DATAOVERFLOW;
			*(ULONGLONG *)to->place += moment.fraction / 100;
		}
		return DBSTATUS_S_OK;
	case DBTYPE_DATE:
		/* A text in the way of databases is not one VariantChangeType reads. */
		if (value->kind == AS_VARIANT && V_VT(&value->variant) == VT_BSTR) {
			DATE date;
			if (!as_moment(value, &moment) || !moment_to_date(&moment, &date))
				return DBSTATUS_E_CANTCONVERTVALUE;
			if (to->length)
				*to->length = sizeof date;
			if (to->place)
				*(DATE *)to->place = date;
			return DBSTATUS_S_OK;
		}
		return put_simple(to, value, type);
	}
	return put_simple(to, value, type);
}

/* the interface */

typedef struct {
	IDataConvert face;
	IDCInfo info;
	LONG references;
} converter;

static BOOL known(DBTYPE type)
{
	const DBTYPE base = type & ~DBTYPE_BYREF;
	return fixed_size(base) || base == DBTYPE_STR || base == DBTYPE_WSTR || base == DBTYPE_BYTES || base == DBTYPE_VARNUMERIC;
}

/* Whether some value of the one type can become one of the other. */
static BOOL converts(DBTYPE from, DBTYPE to)
{
	const DBTYPE source = from & ~DBTYPE_BYREF, wanted = to & ~DBTYPE_BYREF;
	const BOOL moment = source == DBTYPE_DBDATE || source == DBTYPE_DBTIME || source == DBTYPE_DBTIMESTAMP || source == DBTYPE_FILETIME ||
		source == DBTYPE_DATE;
	const BOOL to_moment = wanted == DBTYPE_DBDATE || wanted == DBTYPE_DBTIME || wanted == DBTYPE_DBTIMESTAMP || wanted == DBTYPE_FILETIME ||
		wanted == DBTYPE_DATE;
	const BOOL object = source == DBTYPE_IUNKNOWN || source == DBTYPE_IDISPATCH, to_object = wanted == DBTYPE_IUNKNOWN || wanted == DBTYPE_IDISPATCH;
	const BOOL texts = wanted == DBTYPE_STR || wanted == DBTYPE_WSTR || wanted == DBTYPE_BSTR || wanted == DBTYPE_VARIANT;
	if (!known(from) || !known(to) || wanted == DBTYPE_VARNUMERIC || ((to & DBTYPE_BYREF) && fixed_size(wanted)))
		return FALSE;
	if (source == wanted || source == DBTYPE_VARIANT || source == DBTYPE_STR || source == DBTYPE_WSTR || source == DBTYPE_BSTR)
		return !to_object || source == wanted || source == DBTYPE_VARIANT;
	if (object || to_object)
		return object && (to_object || wanted == DBTYPE_VARIANT);
	if (texts)
		return TRUE;
	if (source == DBTYPE_GUID || source == DBTYPE_BYTES)
		return wanted == DBTYPE_GUID || wanted == DBTYPE_BYTES;
	if (moment)
		return to_moment;
	if (wanted == DBTYPE_BYTES)
		return is_fixed_variant(source);
	return wanted != DBTYPE_GUID && (!to_moment || wanted == DBTYPE_DATE);
}

static HRESULT WINAPI convert_QueryInterface(IDataConvert *face, REFIID riid, void **out)
{
	converter *const self = CONTAINING_RECORD(face, converter, face);
	if (!out)
		return E_INVALIDARG;
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IDataConvert) ? (void *)&self->face :
		IsEqualGUID(riid, &IID_IDCInfo) ? (void *)&self->info : NULL;
	if (!*out)
		return E_NOINTERFACE;
	InterlockedIncrement(&self->references);
	return S_OK;
}

static ULONG WINAPI convert_AddRef(IDataConvert *face) { return InterlockedIncrement(&CONTAINING_RECORD(face, converter, face)->references); }

static ULONG WINAPI convert_Release(IDataConvert *face)
{
	converter *const self = CONTAINING_RECORD(face, converter, face);
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		release_memory(self);
		InterlockedDecrement(&objects);
	}
	return left;
}

static HRESULT WINAPI convert_DataConvert(IDataConvert *face, DBTYPE from, DBTYPE to, DBLENGTH length, DBLENGTH *out_length, void *source, void *place,
	DBLENGTH room, DBSTATUS given, DBSTATUS *out_status, BYTE precision, BYTE scale, DBDATACONVERT flags)
{
	const target into = {place, room, out_length, (to & DBTYPE_BYREF) != 0};
	const DBTYPE wanted = to & ~DBTYPE_BYREF;
	DBSTATUS status = DBSTATUS_S_OK;
	HRESULT result;
	taken value;
	if (!out_status)
		return E_INVALIDARG;
	if (out_length)
		*out_length = 0;
	if (given == DBSTATUS_S_ISNULL || from == DBTYPE_NULL || from == DBTYPE_EMPTY) {
		*out_status = DBSTATUS_S_ISNULL;
		if (wanted == DBTYPE_VARIANT && place) {
			V_VT((VARIANT *)place) = VT_NULL;
			*out_status = DBSTATUS_S_OK;
		}
		return S_OK;
	}
	if (!converts(from, to)) {
		*out_status = DBSTATUS_E_CANTCONVERTVALUE;
		return DB_E_UNSUPPORTEDCONVERSION;
	}
	if (!source)
		return E_INVALIDARG;
	result = take(from, source, length, (flags & DBDATACONVERT_LENGTHFROMNTS) != 0, &value);
	if (SUCCEEDED(result)) {
		/* A VARIANT may say that there is no value, and stay as it is where one is wanted. */
		if (value.kind == AS_VARIANT && wanted != DBTYPE_VARIANT && (V_VT(&value.variant) == VT_NULL || V_VT(&value.variant) == VT_EMPTY))
			status = DBSTATUS_S_ISNULL;
		else
			status = put(&into, &value, wanted, precision, flags & DBDATACONVERT_DECIMALSCALE || precision ? scale : 0);
	} else {
		status = result == DB_E_DATAOVERFLOW ? DBSTATUS_E_DATAOVERFLOW : DBSTATUS_E_CANTCONVERTVALUE;
	}
	VariantClear(&value.variant);
	*out_status = status;
	return status == DBSTATUS_S_OK || status == DBSTATUS_S_ISNULL || status == DBSTATUS_S_TRUNCATED ? S_OK : result == E_OUTOFMEMORY ? result :
		status == DBSTATUS_E_DATAOVERFLOW ? DB_E_DATAOVERFLOW : DB_E_ERRORSOCCURRED;
}

static HRESULT WINAPI convert_CanConvert(IDataConvert *face, DBTYPE from, DBTYPE to)
{
	return !known(from) || !known(to) ? DB_E_BADTYPE : converts(from, to) ? S_OK : S_FALSE;
}

static HRESULT WINAPI convert_GetConversionSize(IDataConvert *face, DBTYPE from, DBTYPE to, DBLENGTH *length, DBLENGTH *out, void *source)
{
	const DBTYPE wanted = to & ~DBTYPE_BYREF;
	DBSTATUS status;
	HRESULT result;
	if (!out)
		return E_INVALIDARG;
	if (!converts(from, to))
		return DB_E_UNSUPPORTEDCONVERSION;
	if (fixed_size(wanted)) {
		*out = fixed_size(wanted);
		return S_OK;
	}
	result = convert_DataConvert(face, from, to, length ? *length : 0, out, source, NULL, 0, DBSTATUS_S_OK, &status, 0, 0,
		length ? DBDATACONVERT_DEFAULT : DBDATACONVERT_LENGTHFROMNTS);
	if (SUCCEEDED(result))
		*out += wanted == DBTYPE_WSTR ? 2 : wanted == DBTYPE_STR ? 1 : 0;
	return result;
}

static IDataConvertVtbl convert_methods = {convert_QueryInterface, convert_AddRef, convert_Release, convert_DataConvert, convert_CanConvert,
	convert_GetConversionSize};

static HRESULT WINAPI info_QueryInterface(IDCInfo *face, REFIID riid, void **out)
{
	return convert_QueryInterface(&CONTAINING_RECORD(face, converter, info)->face, riid, out);
}

static ULONG WINAPI info_AddRef(IDCInfo *face) { return convert_AddRef(&CONTAINING_RECORD(face, converter, info)->face); }

static ULONG WINAPI info_Release(IDCInfo *face) { return convert_Release(&CONTAINING_RECORD(face, converter, info)->face); }

/* The version of OLE DB is all there is to know, and any is right. */
static HRESULT WINAPI info_GetInfo(IDCInfo *face, ULONG count, DCINFOTYPE types[], DCINFO **out)
{
	ULONG index;
	if (!out || (count && !types))
		return E_INVALIDARG;
	if (!(*out = CoTaskMemAlloc(max(count, 1) * sizeof **out)))
		return E_OUTOFMEMORY;
	for (index = 0; index < count; ++index) {
		(*out)[index].eInfoType = types[index];
		VariantInit(&(*out)[index].vData);
		V_VT(&(*out)[index].vData) = VT_UI4;
		V_UI4(&(*out)[index].vData) = OLEDBVER;
	}
	return S_OK;
}

static HRESULT WINAPI info_SetInfo(IDCInfo *face, ULONG count, DCINFO infos[]) { return count && !infos ? E_INVALIDARG : S_OK; }

static IDCInfoVtbl info_methods = {info_QueryInterface, info_AddRef, info_Release, info_GetInfo, info_SetInfo};

HRESULT create_converter(IUnknown *outer, REFIID riid, void **out)
{
	converter *self;
	HRESULT status;
	*out = NULL;
	if (outer)
		return CLASS_E_NOAGGREGATION;
	if (!(self = allocate(sizeof *self)))
		return E_OUTOFMEMORY;
	self->face.lpVtbl = &convert_methods;
	self->info.lpVtbl = &info_methods;
	self->references = 1;
	InterlockedIncrement(&objects);
	status = convert_QueryInterface(&self->face, riid, out);
	convert_Release(&self->face);
	return status;
}
