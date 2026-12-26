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

static HRESULT get_text(const class_object *target, const class_object *in, class_object *out)
{
	BYTE *value;
	DWORD size;
	const LONG status = read_value(in, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, &value, &size);
	if (!status)
		put_text(out, L"sValue", (const WCHAR *)value);
	wmi_free(value);
	return answer(out, status);
}

static HRESULT get_texts(const class_object *target, const class_object *in, class_object *out)
{
	BYTE *value;
	DWORD size;
	ULONG count = 0;
	LONG status = read_value(in, RRF_RT_REG_MULTI_SZ, &value, &size);
	if (!status) {
		const WCHAR **parts;
		for (const WCHAR *at = (const WCHAR *)value; *at; at += lstrlenW(at) + 1)
			count++;
		if ((parts = wmi_alloc((count + 1) * sizeof(*parts)))) {
			count = 0;
			for (const WCHAR *at = (const WCHAR *)value; *at; at += lstrlenW(at) + 1)
				parts[count++] = at;
			put_texts(out, L"sValue", parts, count);
		} else
			status = ERROR_NOT_ENOUGH_MEMORY;
		wmi_free(parts);
	}
	wmi_free(value);
	return answer(out, status);
}

static HRESULT get_number(const class_object *target, const class_object *in, class_object *out)
{
	BYTE *value;
	DWORD size;
	const LONG status = read_value(in, RRF_RT_REG_DWORD, &value, &size);
	if (!status)
		put_number(out, L"uValue", *(const DWORD *)value);
	wmi_free(value);
	return answer(out, status);
}

static HRESULT get_long(const class_object *target, const class_object *in, class_object *out)
{
	BYTE *value;
	DWORD size;
	const LONG status = read_value(in, RRF_RT_REG_QWORD, &value, &size);
	if (!status)
		put_number(out, L"uValue", *(const ULONGLONG *)value);
	wmi_free(value);
	return answer(out, status);
}

static HRESULT get_bytes(const class_object *target, const class_object *in, class_object *out)
{
	BYTE *value;
	DWORD size;
	const LONG status = read_value(in, RRF_RT_REG_BINARY, &value, &size);
	if (!status)
		put_bytes(out, L"uValue", value, size);
	wmi_free(value);
	return answer(out, status);
}

static HRESULT write_value(const class_object *in, class_object *out, DWORD kind, const void *value, DWORD size)
{
	HKEY key;
	LONG status = value ? open_key(in, KEY_SET_VALUE, &key) : ERROR_INVALID_PARAMETER;
	if (!status) {
		status = RegSetValueExW(key, text_of(in, L"sValueName"), 0, kind, value, size);
		RegCloseKey(key);
	}
	return answer(out, status);
}

static HRESULT write_text(const class_object *in, class_object *out, DWORD kind)
{
	const WCHAR *value = text_of(in, L"sValue");
	return write_value(in, out, kind, value ? value : L"", value ? (lstrlenW(value) + 1) * sizeof(*value) : sizeof(*value));
}

static HRESULT set_text(const class_object *target, const class_object *in, class_object *out)
{
	return write_text(in, out, REG_SZ);
}

static HRESULT set_expanding(const class_object *target, const class_object *in, class_object *out)
{
	return write_text(in, out, REG_EXPAND_SZ);
}

static HRESULT set_number(const class_object *target, const class_object *in, class_object *out)
{
	/* The number the class gives when the caller leaves it out. */
	const DWORD value = number_of(in, L"uValue", 3);
	return write_value(in, out, REG_DWORD, &value, sizeof value);
}

static HRESULT set_long(const class_object *target, const class_object *in, class_object *out)
{
	const WCHAR *text = text_of(in, L"uValue");
	ULONGLONG value = 0;
	for (; text && *text >= '0' && *text <= '9'; text++)
		value = value * 10 + *text - '0';
	return write_value(in, out, REG_QWORD, &value, sizeof value);
}

static HRESULT set_texts(const class_object *target, const class_object *in, class_object *out)
{
	const VARIANT *value = value_of(in, L"sValue");
	SAFEARRAY *array = value && V_VT(value) == (VT_ARRAY | VT_BSTR) ? V_ARRAY(value) : NULL;
	BSTR *texts;
	DWORD length = 1;
	if (!array || FAILED(SafeArrayAccessData(array, (void **)&texts)))
		return answer(out, ERROR_INVALID_PARAMETER);
	const ULONG count = array->rgsabound[0].cElements;
	for (ULONG i = 0; i < count; i++)
		length += lstrlenW(texts[i]) + 1;
	WCHAR *block = wmi_alloc(length * sizeof(*block)), *at = block;
	if (block) {
		for (ULONG i = 0; i < count; i++) {
			lstrcpyW(at, texts[i] ? texts[i] : L"");
			at += lstrlenW(at) + 1;
		}
		*at = 0;
	}
	SafeArrayUnaccessData(array);
	const HRESULT status = write_value(in, out, REG_MULTI_SZ, block, length * sizeof(*block));
	wmi_free(block);
	return status;
}

static HRESULT set_bytes(const class_object *target, const class_object *in, class_object *out)
{
	const VARIANT *value = value_of(in, L"uValue");
	SAFEARRAY *array = value && V_VT(value) == (VT_ARRAY | VT_UI1) ? V_ARRAY(value) : NULL;
	void *bytes;
	if (!array || FAILED(SafeArrayAccessData(array, &bytes)))
		return answer(out, ERROR_INVALID_PARAMETER);
	const HRESULT status = write_value(in, out, REG_BINARY, bytes, array->rgsabound[0].cElements);
	SafeArrayUnaccessData(array);
	return status;
}

static const class_method registry_methods[] = {
	{L"CreateKey", &key_in_schema, &status_out_schema, TRUE, create_key}, {L"DeleteKey", &key_in_schema, &status_out_schema, TRUE, delete_key},
	{L"EnumKey", &key_in_schema, &names_out_schema, TRUE, enum_key}, {L"EnumValues", &key_in_schema, &values_out_schema, TRUE, enum_values},
	{L"DeleteValue", &value_in_schema, &status_out_schema, TRUE, delete_value}, {L"CheckAccess", &access_in_schema, &access_out_schema, TRUE, check_access},
	{L"GetStringValue", &value_in_schema, &text_out_schema, TRUE, get_text}, {L"GetExpandedStringValue", &value_in_schema, &text_out_schema, TRUE, get_text},
	{L"GetMultiStringValue", &value_in_schema, &texts_out_schema, TRUE, get_texts}, {L"GetDWORDValue", &value_in_schema, &number_out_schema, TRUE, get_number},
	{L"GetQWORDValue", &value_in_schema, &long_out_schema, TRUE, get_long}, {L"GetBinaryValue", &value_in_schema, &bytes_out_schema, TRUE, get_bytes},
	{L"SetStringValue", &text_in_schema, &status_out_schema, TRUE, set_text}, {L"SetExpandedStringValue", &text_in_schema, &status_out_schema, TRUE, set_expanding},
	{L"SetMultiStringValue", &texts_in_schema, &status_out_schema, TRUE, set_texts}, {L"SetDWORDValue", &number_in_schema, &status_out_schema, TRUE, set_number},
	{L"SetQWORDValue", &long_in_schema, &status_out_schema, TRUE, set_long}, {L"SetBinaryValue", &bytes_in_schema, &status_out_schema, TRUE, set_bytes},
};

/* ---- restore points ---- */

static const class_property restore_point[] = {
	{L"CreationTime", CIM_STRING}, {L"Description", CIM_STRING}, {L"EventType", CIM_UINT32}, {L"RestorePointType", CIM_UINT32}, {L"SequenceNumber", CIM_UINT32, TRUE},
};
static const class_property point_in[] = {{L"Description", CIM_STRING}, {L"EventType", CIM_UINT32}, {L"RestorePointType", CIM_UINT32}};
static const class_property drive_in[] = {{L"Drive", CIM_STRING}, {L"WaitTillEnabled", CIM_BOOLEAN}};
static const class_property off_in[] = {{L"Drive", CIM_STRING}};
static const class_property sequence_in[] = {{L"SequenceNumber", CIM_UINT32}};
PARAMETERS(point_in);
PARAMETERS(drive_in);
PARAMETERS(off_in);
PARAMETERS(sequence_in);

/* As on a machine whose protection is off: asking for a point or for the protection itself goes well and makes none. */
static HRESULT accept_only(const class_object *target, const class_object *in, class_object *out)
{
	return answer(out, ERROR_SUCCESS);
}

static HRESULT no_point(const class_object *target, const class_object *in, class_object *out)
{
	return answer(out, ERROR_INVALID_DATA);
}

static const class_method restore_methods[] = {
	{L"CreateRestorePoint", &point_in_schema, &status_out_schema, TRUE, accept_only}, {L"Enable", &drive_in_schema, &status_out_schema, TRUE, accept_only},
	{L"Disable", &off_in_schema, &status_out_schema, TRUE, accept_only}, {L"GetLastRestoreStatus", NULL, &status_out_schema, TRUE, accept_only},
	{L"Restore", &sequence_in_schema, &status_out_schema, TRUE, no_point},
};

/* ---- who may use the namespace ---- */

static const class_property sd_out[] = {{L"ReturnValue", CIM_UINT32}, {L"SD", CIM_UINT8 | CIM_FLAG_ARRAY}};
static const class_property sd_in[] = {{L"SD", CIM_UINT8 | CIM_FLAG_ARRAY}};
PARAMETERS(sd_out);
PARAMETERS(sd_in);

/* The administrators everything, the services and the users what reading takes. */
static HRESULT get_security(const class_object *target, const class_object *in, class_object *out)
{
	PSECURITY_DESCRIPTOR descriptor;
	ULONG size;
	if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"O:BAG:BAD:(A;CI;CCDCLCSWRPWPRCWD;;;BA)(A;CI;CCDCRP;;;NS)(A;CI;CCDCRP;;;LS)(A;CI;CCDCRP;;;AU)",
		SDDL_REVISION_1, &descriptor, &size))
		return answer(out, GetLastError());
	put_bytes(out, L"SD", descriptor, size);
	LocalFree(descriptor);
	return answer(out, ERROR_SUCCESS);
}

static const class_method security_methods[] = {
	{L"GetSD", NULL, &sd_out_schema, TRUE, get_security}, {L"SetSD", &sd_in_schema, &status_out_schema, TRUE, accept_only},
};

static void fill_nothing(const class_schema *schema, instance_list *list)
{
}

/* The registry's class is in both namespaces programs look for it in. */
static const class_schema schemas[] = {
	{L"StdRegProv", NULL, 0, fill_nothing, PROPERTIES(registry_methods)},
	{L"StdRegProv", NULL, 0, fill_nothing, PROPERTIES(registry_methods), L"default"},
	{L"SystemRestore", PROPERTIES(restore_point), fill_nothing, PROPERTIES(restore_methods), L"default"},
	{L"__SystemSecurity", NULL, 0, fill_nothing, PROPERTIES(security_methods)},
};
const schema_table method_classes = {PROPERTIES(schemas)};
