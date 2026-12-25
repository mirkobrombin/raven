/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msdasql component: the parameters of a command. */
#include "provider.h"

/* The names a consumer gives to the types of its parameters. */
static const struct {
	const WCHAR *name;
	DBTYPE type;
	BOOL is_long;
} type_names[] = {
	{L"DBTYPE_I1", DBTYPE_I1}, {L"DBTYPE_I2", DBTYPE_I2}, {L"DBTYPE_I4", DBTYPE_I4}, {L"DBTYPE_I8", DBTYPE_I8}, {L"DBTYPE_UI1", DBTYPE_UI1},
	{L"DBTYPE_UI2", DBTYPE_UI2}, {L"DBTYPE_UI4", DBTYPE_UI4}, {L"DBTYPE_UI8", DBTYPE_UI8}, {L"DBTYPE_R4", DBTYPE_R4}, {L"DBTYPE_R8", DBTYPE_R8},
	{L"DBTYPE_CY", DBTYPE_CY}, {L"DBTYPE_DECIMAL", DBTYPE_DECIMAL}, {L"DBTYPE_NUMERIC", DBTYPE_NUMERIC}, {L"DBTYPE_BOOL", DBTYPE_BOOL},
	{L"DBTYPE_ERROR", DBTYPE_ERROR}, {L"DBTYPE_VARIANT", DBTYPE_VARIANT}, {L"DBTYPE_GUID", DBTYPE_GUID}, {L"DBTYPE_DATE", DBTYPE_DATE},
	{L"DBTYPE_DBDATE", DBTYPE_DBDATE}, {L"DBTYPE_DBTIME", DBTYPE_DBTIME}, {L"DBTYPE_DBTIMESTAMP", DBTYPE_DBTIMESTAMP}, {L"DBTYPE_FILETIME", DBTYPE_FILETIME},
	{L"DBTYPE_BSTR", DBTYPE_WSTR}, {L"DBTYPE_CHAR", DBTYPE_STR}, {L"DBTYPE_VARCHAR", DBTYPE_STR}, {L"DBTYPE_LONGVARCHAR", DBTYPE_STR, TRUE},
	{L"DBTYPE_WCHAR", DBTYPE_WSTR}, {L"DBTYPE_WVARCHAR", DBTYPE_WSTR}, {L"DBTYPE_WLONGVARCHAR", DBTYPE_WSTR, TRUE}, {L"DBTYPE_BINARY", DBTYPE_BYTES},
	{L"DBTYPE_VARBINARY", DBTYPE_BYTES}, {L"DBTYPE_LONGVARBINARY", DBTYPE_BYTES, TRUE},
};

void clear_declarations(declaration_list *list)
{
	int index;
	for (index = 0; index < list->count; ++index)
		release_memory(list->items[index].name);
	release_memory(list->items);
	list->items = NULL;
	list->count = 0;
}

static BOOL grow(declaration_list *list, int count)
{
	declaration *made;
	if (count <= list->count)
		return TRUE;
	if (!(made = allocate(count * sizeof *made)))
		return FALSE;
	CopyMemory(made, list->items, list->count * sizeof *made);
	release_memory(list->items);
	list->items = made;
	list->count = count;
	return TRUE;
}

HRESULT declare_parameters(declaration_list *list, DB_UPARAMS count, const DB_UPARAMS *ordinals, const DBPARAMBINDINFO *infos)
{
	DB_UPARAMS index;
	int each;
	if (!count) {
		clear_declarations(list);
		return S_OK;
	}
	if (!ordinals)
		return E_INVALIDARG;
	for (index = 0; index < count; ++index) {
		const int place = (int)ordinals[index] - 1;
		declaration *into;
		if (place < 0 || place >= 0x7fff)
			return E_INVALIDARG;
		if (!infos) {
			if (place < list->count) {
				release_memory(list->items[place].name);
				ZeroMemory(list->items + place, sizeof *list->items);
			}
			continue;
		}
		for (each = 0; each < (int)ARRAYSIZE(type_names); ++each)
			if (infos[index].pwszDataSourceType && !lstrcmpiW(infos[index].pwszDataSourceType, type_names[each].name))
				break;
		if (each == ARRAYSIZE(type_names))
			return DB_E_BADTYPENAME;
		if (!grow(list, place + 1))
			return E_OUTOFMEMORY;
		into = list->items + place;
		release_memory(into->name);
		into->name = copy_text(infos[index].pwszName);
		into->type = type_names[each].type;
		into->flags = infos[index].dwFlags | (type_names[each].is_long ? DBPARAMFLAGS_ISLONG : 0);
		into->size = infos[index].ulParamSize;
		into->precision = infos[index].bPrecision;
		into->scale = infos[index].bScale;
		into->known = TRUE;
	}
	return S_OK;
}

HRESULT derive_parameters(declaration_list *list, statement *from)
{
	SQLSMALLINT count = 0;
	int index;
	if (!SQL_SUCCEEDED(SQLNumParams(from->handle, &count)))
		return fail(SQL_HANDLE_STMT, from->handle, &IID_ICommandWithParameters);
	if (!grow(list, count))
		return E_OUTOFMEMORY;
	for (index = 0; index < count; ++index) {
		declaration *const into = list->items + index;
		SQLSMALLINT type, digits, nullable;
		SQLULEN size;
		if (into->known)
			continue;
		if (!SQL_SUCCEEDED(SQLDescribeParam(from->handle, (SQLUSMALLINT)(index + 1), &type, &size, &digits, &nullable)))
			return fail(SQL_HANDLE_STMT, from->handle, &IID_ICommandWithParameters);
		into->type = type_of_sql(type, FALSE);
		into->flags = DBPARAMFLAGS_ISINPUT | (nullable == SQL_NO_NULLS ? 0 : DBPARAMFLAGS_ISNULLABLE) |
			(type == SQL_LONGVARCHAR || type == SQL_WLONGVARCHAR || type == SQL_LONGVARBINARY ? DBPARAMFLAGS_ISLONG : 0);
		into->size = size;
		into->precision = into->type == DBTYPE_NUMERIC ? (BYTE)min(size, 38) : 0xff;
		into->scale = into->type == DBTYPE_NUMERIC || into->type == DBTYPE_DBTIMESTAMP ? (BYTE)digits : 0xff;
		into->known = TRUE;
	}
	return S_OK;
}

HRESULT describe_parameters(const declaration_list *list, DB_UPARAMS *count, DBPARAMINFO **out, OLECHAR **names)
{
	size_t letters = 0;
	WCHAR *text = NULL;
	int index;
	*count = 0;
	*out = NULL;
	if (names)
		*names = NULL;
	if (!list->count)
		return S_OK;
	for (index = 0; index < list->count; ++index)
		letters += list->items[index].name ? lstrlenW(list->items[index].name) + 1 : 0;
	if (!(*out = CoTaskMemAlloc(list->count * sizeof **out)))
		return E_OUTOFMEMORY;
	if (names && letters && !(text = *names = CoTaskMemAlloc(letters * sizeof(WCHAR)))) {
		CoTaskMemFree(*out);
		*out = NULL;
		return E_OUTOFMEMORY;
	}
	ZeroMemory(*out, list->count * sizeof **out);
	for (index = 0; index < list->count; ++index) {
		const declaration *const from = list->items + index;
		DBPARAMINFO *const info = *out + index;
		info->dwFlags = from->flags;
		info->iOrdinal = index + 1;
		if (text && from->name) {
			info->pwszName = lstrcpyW(text, from->name);
			text += lstrlenW(text) + 1;
		}
		info->ulParamSize = from->size;
		info->wType = from->type;
		info->bPrecision = from->precision;
		info->bScale = from->scale;
	}
	*count = list->count;
	return S_OK;
}

/* The type a value has in the buffer that goes to ODBC. */
static DBTYPE stored_type(SQLSMALLINT c_type, DBTYPE type)
{
	return c_type == SQL_C_WCHAR ? DBTYPE_WSTR : c_type == SQL_C_TYPE_TIMESTAMP ? DBTYPE_DBTIMESTAMP : c_type == SQL_C_BIT ? DBTYPE_BOOL :
		type == DBTYPE_ERROR ? DBTYPE_I4 : type;
}

/* The digits of a number in writing, and those after its point. */
static void measure_number(const WCHAR *text, SQLULEN *size, SQLSMALLINT *digits)
{
	BOOL behind = FALSE;
	*size = 0;
	*digits = 0;
	for (; *text; ++text) {
		if (*text == '.')
			behind = TRUE;
		else if (*text >= '0' && *text <= '9') {
			++*size;
			*digits += behind;
		}
	}
}

/* Puts the value the consumer gives into the buffer of a parameter. */
static HRESULT store_value(parameter *into, const DBBINDING *binding, const BYTE *base)
{
	const DBTYPE from = binding->wType;
	const void *value = base + binding->obValue;
	const DBTYPE plain = from & ~DBTYPE_BYREF;
	const DBLENGTH length = binding->dwPart & DBPART_LENGTH ? *(const DBLENGTH *)(base + binding->obLength) :
		plain == DBTYPE_WSTR ? (DBLENGTH)lstrlenW(from & DBTYPE_BYREF ? *(WCHAR *const *)value : value) * sizeof(WCHAR) :
		plain == DBTYPE_STR ? (DBLENGTH)lstrlenA(from & DBTYPE_BYREF ? *(char *const *)value : value) : binding->cbMaxLen;
	const DBSTATUS given = binding->dwPart & DBPART_STATUS ? *(const DBSTATUS *)(base + binding->obStatus) : DBSTATUS_S_OK;
	DBLENGTH size = 0;
	DBSTATUS status;
	void *data = NULL;
	if (given == DBSTATUS_S_ISNULL || given == DBSTATUS_S_DEFAULT || ((plain == DBTYPE_VARIANT) && !(from & DBTYPE_BYREF) &&
		(V_VT((const VARIANT *)value) == VT_NULL || V_VT((const VARIANT *)value) == VT_EMPTY))) {
		into->length = given == DBSTATUS_S_DEFAULT ? SQL_DEFAULT_PARAM : SQL_NULL_DATA;
		return S_OK;
	}
	if (into->c_type == SQL_C_WCHAR || into->c_type == SQL_C_BINARY) {
		status = convert_value(from, (into->c_type == SQL_C_WCHAR ? DBTYPE_WSTR : DBTYPE_BYTES) | DBTYPE_BYREF, length, &size, value, &data, sizeof data, 0, 0);
		if (status != DBSTATUS_S_OK || !data)
			return DB_E_CANTCONVERTVALUE;
		if (size + sizeof(WCHAR) > (DBLENGTH)into->room) {
			release_memory(into->data);
			into->room = (SQLLEN)size + sizeof(WCHAR);
			if (!(into->data = allocate(into->room))) {
				CoTaskMemFree(data);
				return E_OUTOFMEMORY;
			}
		}
		CopyMemory(into->data, data, size);
		CoTaskMemFree(data);
	} else {
		status = convert_value(from, into->type, length, &size, value, into->data, into->room, 0, 0);
		if (status != DBSTATUS_S_OK && status != DBSTATUS_S_TRUNCATED)
			return DB_E_CANTCONVERTVALUE;
		if (into->type == DBTYPE_BOOL)
			*(BYTE *)into->data = *(VARIANT_BOOL *)into->data ? 1 : 0;
	}
	into->length = (SQLLEN)size;
	return S_OK;
}

HRESULT bind_parameters(statement *self, const declaration_list *list, const accessor *wanted, void *data)
{
	enum { UNKNOWN_ROOM = 8000 };
	DBCOUNTITEM index;
	free_parameters(self);
	if (!wanted || !wanted->count)
		return S_OK;
	self->parameters = allocate((size_t)wanted->count * sizeof *self->parameters);
	self->bindings = allocate((size_t)wanted->count * sizeof *self->bindings);
	if (!self->parameters || !self->bindings)
		return E_OUTOFMEMORY;
	/* The consumer may let go of its accessor before the values come out. */
	CopyMemory(self->bindings, wanted->bindings, (size_t)wanted->count * sizeof *self->bindings);
	self->parameter_count = (int)wanted->count;
	for (index = 0; index < wanted->count; ++index) {
		const DBBINDING *const binding = self->bindings + index;
		const declaration *const own = binding->iOrdinal <= (DBORDINAL)list->count && list->items[binding->iOrdinal - 1].known ?
			list->items + binding->iOrdinal - 1 : NULL;
		parameter *const into = self->parameters + index;
		DBTYPE type = own ? own->type : binding->wType & ~DBTYPE_BYREF;
		HRESULT status;
		into->binding = binding;
		into->direction = binding->eParamIO == DBPARAMIO_OUTPUT ? SQL_PARAM_OUTPUT :
			binding->eParamIO == (DBPARAMIO_INPUT | DBPARAMIO_OUTPUT) ? SQL_PARAM_INPUT_OUTPUT : SQL_PARAM_INPUT;
		if (type == DBTYPE_VARIANT && !(binding->wType & DBTYPE_BYREF) && binding->wType == DBTYPE_VARIANT && into->direction != SQL_PARAM_OUTPUT)
			type = V_VT((const VARIANT *)((const BYTE *)data + binding->obValue)) & ~VT_BYREF;
		if (type == (VT_ARRAY | VT_UI1))
			type = DBTYPE_BYTES;
		if (type == VT_INT || type == VT_UINT)
			type = type == VT_UINT ? DBTYPE_UI4 : DBTYPE_I4;
		sql_of_type(type, &into->c_type, &into->sql_type);
		into->type = stored_type(into->c_type, type);
		into->room = into->c_type == SQL_C_WCHAR || into->c_type == SQL_C_BINARY ? 64 : 32;
		if (into->direction != SQL_PARAM_INPUT && into->room == 64) {
			const DBLENGTH room = max(own ? own->size : 0, binding->wType & DBTYPE_BYREF || binding->wType == DBTYPE_BSTR || binding->wType == DBTYPE_VARIANT ?
				0 : binding->cbMaxLen);
			into->room = (SQLLEN)(min(room ? room : UNKNOWN_ROOM, 0x3ffffff0) + 1) * sizeof(WCHAR);
		}
		if (into->direction != SQL_PARAM_INPUT)
			self->caller_data = data;
		if (!(into->data = allocate(into->room)))
			return E_OUTOFMEMORY;
		if (into->direction != SQL_PARAM_OUTPUT && FAILED(status = store_value(into, binding, data))) {
			bind_status(binding, data, DBSTATUS_E_CANTCONVERTVALUE);
			return DB_E_ERRORSOCCURRED;
		}
		if (into->sql_type == SQL_DECIMAL) {
			if (into->direction == SQL_PARAM_INPUT)
				measure_number(into->data, &into->size, &into->digits);
			if (own && own->precision && own->precision != 0xff) {
				into->size = max(into->size, own->precision);
				into->digits = max(into->digits, own->scale == 0xff ? 0 : own->scale);
			}
			into->size = into->size ? into->size : 38;
		} else if (into->sql_type == SQL_TYPE_TIMESTAMP) {
			into->size = 23;
			into->digits = 3;
		} else if (into->c_type == SQL_C_WCHAR || into->c_type == SQL_C_BINARY) {
			const SQLULEN held = into->length > 0 ? into->length / (into->c_type == SQL_C_WCHAR ? sizeof(WCHAR) : 1) : 0;
			into->size = max(max(held, own && own->size != ~(DBLENGTH)0 ? (SQLULEN)own->size : 0), 1);
			if ((own && own->flags & DBPARAMFLAGS_ISLONG) || into->size > UNKNOWN_ROOM)
				into->sql_type = into->sql_type == SQL_VARCHAR ? SQL_LONGVARCHAR : into->sql_type == SQL_WVARCHAR ? SQL_WLONGVARCHAR : SQL_LONGVARBINARY;
		}
		if (!SQL_SUCCEEDED(SQLBindParameter(self->handle, (SQLUSMALLINT)binding->iOrdinal, into->direction, into->c_type, into->sql_type, into->size,
			into->digits, into->data, into->room, &into->length)))
			return fail(SQL_HANDLE_STMT, self->handle, &IID_ICommand);
	}
	return S_OK;
}
