/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven management instrumentation component: the classes that are all methods. StdRegProv reads and changes the registry, restore points are never
 * made as there is nothing to bring back, and __SystemSecurity tells who may use a namespace. */
#include "wmi.h"
#include <sddl.h>

/* ---- the registry ---- */

/* The parameters of every method begin with where; what follows is the value's name and what is read or written. */
#define WHERE {L"hDefKey", CIM_UINT32}, {L"sSubKeyName", CIM_STRING}
#define VALUE WHERE, {L"sValueName", CIM_STRING}

static const class_property key_in[] = {WHERE};
static const class_property value_in[] = {VALUE};
static const class_property access_in[] = {WHERE, {L"uRequired", CIM_UINT32}};
static const class_property text_in[] = {VALUE, {L"sValue", CIM_STRING}};
static const class_property texts_in[] = {VALUE, {L"sValue", CIM_STRING | CIM_FLAG_ARRAY}};
static const class_property number_in[] = {VALUE, {L"uValue", CIM_UINT32}};
static const class_property long_in[] = {VALUE, {L"uValue", CIM_UINT64}};
static const class_property bytes_in[] = {VALUE, {L"uValue", CIM_UINT8 | CIM_FLAG_ARRAY}};
static const class_property status_out[] = {{L"ReturnValue", CIM_UINT32}};
static const class_property access_out[] = {{L"bGranted", CIM_BOOLEAN}, {L"ReturnValue", CIM_UINT32}};
static const class_property names_out[] = {{L"ReturnValue", CIM_UINT32}, {L"sNames", CIM_STRING | CIM_FLAG_ARRAY}};
static const class_property values_out[] = {{L"ReturnValue", CIM_UINT32}, {L"sNames", CIM_STRING | CIM_FLAG_ARRAY}, {L"Types", CIM_SINT32 | CIM_FLAG_ARRAY}};
static const class_property text_out[] = {{L"ReturnValue", CIM_UINT32}, {L"sValue", CIM_STRING}};
static const class_property texts_out[] = {{L"ReturnValue", CIM_UINT32}, {L"sValue", CIM_STRING | CIM_FLAG_ARRAY}};
static const class_property number_out[] = {{L"ReturnValue", CIM_UINT32}, {L"uValue", CIM_UINT32}};
static const class_property long_out[] = {{L"ReturnValue", CIM_UINT32}, {L"uValue", CIM_UINT64}};
static const class_property bytes_out[] = {{L"ReturnValue", CIM_UINT32}, {L"uValue", CIM_UINT8 | CIM_FLAG_ARRAY}};

#define PARAMETERS(name) static const class_schema name##_schema = {L"__PARAMETERS", PROPERTIES(name)}
PARAMETERS(key_in);
PARAMETERS(value_in);
PARAMETERS(access_in);
PARAMETERS(text_in);
PARAMETERS(texts_in);
PARAMETERS(number_in);
PARAMETERS(long_in);
PARAMETERS(bytes_in);
PARAMETERS(status_out);
PARAMETERS(access_out);
PARAMETERS(names_out);
PARAMETERS(values_out);
PARAMETERS(text_out);
PARAMETERS(texts_out);
PARAMETERS(number_out);
PARAMETERS(long_out);
PARAMETERS(bytes_out);

static HRESULT answer(class_object *out, LONG status)
{
	put_number(out, L"ReturnValue", (ULONG)status);
	return S_OK;
}

/* The key the parameters name; that of the machine when they leave the first out. */
static HKEY root_of(const class_object *in)
{
	return (HKEY)(LONG_PTR)number_of(in, L"hDefKey", (LONG)0x80000002);
}

static LONG open_key(const class_object *in, REGSAM access, HKEY *key)
{
	return RegOpenKeyExW(root_of(in), text_of(in, L"sSubKeyName"), 0, access, key);
}

static HRESULT create_key(const class_object *target, const class_object *in, class_object *out)
{
	const WCHAR *name = text_of(in, L"sSubKeyName");
	HKEY key;
	const LONG status = name ? RegCreateKeyExW(root_of(in), name, 0, NULL, 0, KEY_READ, NULL, &key, NULL) : ERROR_INVALID_PARAMETER;
	if (!status)
		RegCloseKey(key);
	return answer(out, status);
}

static HRESULT delete_key(const class_object *target, const class_object *in, class_object *out)
{
	const WCHAR *name = text_of(in, L"sSubKeyName");
	return answer(out, name ? RegDeleteKeyW(root_of(in), name) : ERROR_INVALID_PARAMETER);
}

static HRESULT delete_value(const class_object *target, const class_object *in, class_object *out)
{
	HKEY key;
	LONG status = open_key(in, KEY_SET_VALUE, &key);
	if (!status) {
		status = RegDeleteValueW(key, text_of(in, L"sValueName"));
		RegCloseKey(key);
	}
	return answer(out, status);
}

static HRESULT check_access(const class_object *target, const class_object *in, class_object *out)
{
	HKEY key;
	/* Reading and writing values, when the caller does not say. */
	const LONG status = open_key(in, number_of(in, L"uRequired", KEY_QUERY_VALUE | KEY_SET_VALUE), &key);
	if (!status)
		RegCloseKey(key);
	put_number(out, L"bGranted", !status);
	return answer(out, status);
}

/* The names below a key, of its keys or of its values with their kinds. */
static LONG list_names(HKEY key, BOOL values, class_object *out)
{
	DWORD count = 0, longest = 0, got = 0;
	LONG status = RegQueryInfoKeyW(key, NULL, NULL, NULL, values ? NULL : &count, values ? NULL : &longest, NULL, values ? &count : NULL, values ? &longest : NULL,
		NULL, NULL, NULL);
	if (status || !count)
		return status;
	const DWORD room = longest + 1;
	const WCHAR **names = wmi_alloc(count * sizeof(*names));
	WCHAR *text = wmi_alloc((SIZE_T)count * room * sizeof(*text));
	LONG *kinds = wmi_alloc(count * sizeof(*kinds));
	if (names && text && kinds) {
		while (got < count) {
			DWORD length = room, kind = 0;
			WCHAR *name = text + (SIZE_T)got * room;
			if (values ? RegEnumValueW(key, got, name, &length, NULL, &kind, NULL, NULL) : RegEnumKeyExW(key, got, name, &length, NULL, NULL, NULL, NULL))
				break;
			kinds[got] = kind;
			names[got++] = name;
		}
		put_texts(out, L"sNames", names, got);
		if (values)
			put_numbers(out, L"Types", kinds, got);
	} else
		status = ERROR_NOT_ENOUGH_MEMORY;
	wmi_free(names);
	wmi_free(text);
	wmi_free(kinds);
	return status;
}

static HRESULT enum_key(const class_object *target, const class_object *in, class_object *out)
{
	HKEY key;
	LONG status = open_key(in, KEY_READ, &key);
	if (!status) {
		status = list_names(key, FALSE, out);
		RegCloseKey(key);
	}
	return answer(out, status);
}

static HRESULT enum_values(const class_object *target, const class_object *in, class_object *out)
{
	HKEY key;
	LONG status = open_key(in, KEY_READ, &key);
	if (!status) {
		status = list_names(key, TRUE, out);
		RegCloseKey(key);
	}
	return answer(out, status);
}

/* A value of one of the kinds asked for, with two zeros behind it so that any text in it ends; the caller frees it. */
static LONG read_value(const class_object *in, DWORD kinds, BYTE **value, DWORD *size)
{
	HKEY key;
	LONG status = open_key(in, KEY_QUERY_VALUE, &key);
	*value = NULL;
	*size = 0;
	if (status)
		return status;
	/* Texts with names in them come with what these stand for. */
	status = RegGetValueW(key, NULL, text_of(in, L"sValueName"), kinds, NULL, NULL, size);
	if (!status) {
		*value = wmi_alloc(*size + 2 * sizeof(WCHAR));
		status = *value ? RegGetValueW(key, NULL, text_of(in, L"sValueName"), kinds, NULL, *value, size) : ERROR_NOT_ENOUGH_MEMORY;
	}
	RegCloseKey(key);
	if (status) {
		wmi_free(*value);
		*value = NULL;
		/* WMI's own answer for a value of another kind. */
		return status == ERROR_UNSUPPORTED_TYPE ? (LONG)WBEM_E_TYPE_MISMATCH : status == ERROR_FILE_NOT_FOUND ? 1 : status;
	}
	return ERROR_SUCCESS;
}
