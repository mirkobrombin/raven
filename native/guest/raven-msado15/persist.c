/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msado15 component: recordsets as XML, columns first and then a row element for each row, with the changes that wait for the
 * database kept apart. */
#include "ado.h"
#include <xmllite.h>

static const IID reader_iid = {0x7279fc81, 0x709d, 0x4095, {0xb6, 0x3d, 0x69, 0xfe, 0x4b, 0x0d, 0x90, 0x30}};

/* How each type is written: `kind` is that of the XML data types, `detail` tells apart what they do not. */
static const struct {
	DataTypeEnum type;
	const WCHAR *kind, *detail;
} types[] = {
	{adTinyInt, L"i1"}, {adSmallInt, L"i2"}, {adInteger, L"int"}, {adInteger, L"i4"}, {adBigInt, L"i8"}, {adUnsignedTinyInt, L"ui1"}, {adUnsignedSmallInt, L"ui2"},
	{adUnsignedInt, L"ui4"}, {adUnsignedBigInt, L"ui8"}, {adSingle, L"r4"}, {adDouble, L"float"}, {adDouble, L"r8"}, {adCurrency, L"number", L"currency"},
	{adDecimal, L"number", L"decimal"}, {adVarNumeric, L"number", L"varnumeric"}, {adNumeric, L"number", L"numeric"}, {adNumeric, L"number"},
	{adCurrency, L"fixed.14.4"}, {adBoolean, L"boolean"}, {adGUID, L"uuid"}, {adDBTimeStamp, L"dateTime", L"timestamp"}, {adFileTime, L"dateTime", L"filetime"},
	{adDate, L"dateTime", L"variantdate"}, {adDate, L"dateTime"}, {adDBDate, L"date"}, {adDBTime, L"time"}, {adVarBinary, L"bin.hex"},
	{adVarChar, L"string", L"str"}, {adError, L"int", L"error"}, {adVariant, L"string", L"variant"}, {adVarWChar, L"string"},
};

/* writing */

typedef struct {
	WCHAR *text;
	size_t length, room;
	BOOL failed;
} writer;

static void add_length(writer *into, const WCHAR *text, size_t length)
{
	if (into->length + length > into->room && !into->failed) {
		const size_t room = (into->length + length) * 2 + 1024;
		WCHAR *const grown = allocate(room * sizeof *grown);
		if (grown) {
			CopyMemory(grown, into->text, into->length * sizeof *grown);
			release_memory(into->text);
			into->text = grown;
			into->room = room;
		} else {
			into->failed = TRUE;
		}
	}
	if (into->failed)
		return;
	CopyMemory(into->text + into->length, text, length * sizeof *text);
	into->length += length;
}

static void add(writer *into, const WCHAR *text) { add_length(into, text, lstrlenW(text)); }

static void add_escaped(writer *into, const WCHAR *text, size_t length)
{
	WCHAR number[16];
	for (; length; --length, ++text) {
		switch (*text) {
		case '&': add(into, L"&amp;"); break;
		case '<': add(into, L"&lt;"); break;
		case '>': add(into, L"&gt;"); break;
		case '\'': add(into, L"&#x27;"); break;
		case '"': add(into, L"&#x22;"); break;
		default:
			if (*text >= ' ') {
				add_length(into, text, 1);
			} else {
				wsprintfW(number, L"&#x%x;", *text);
				add(into, number);
			}
		}
	}
}

static void add_attribute(writer *into, const WCHAR *name, const WCHAR *value)
{
	if (!value)
		return;
	add(into, L" ");
	add(into, name);
	add(into, L"='");
	add_escaped(into, value, lstrlenW(value));
	add(into, L"'");
}

static void add_number(writer *into, const WCHAR *name, LONG value)
{
	WCHAR text[16];
	wsprintfW(text, L"%d", value);
	add_attribute(into, name, text);
}

/* A field whose name is none of XML gets another, and keeps its own beside it. */
static BOOL is_plain(const WCHAR *name)
{
	const WCHAR *at;
	if (!IsCharAlphaW(*name) && *name != '_')
		return FALSE;
	for (at = name; *at; ++at)
		if (*at > 0x7e || (!IsCharAlphaNumericW(*at) && *at != '_' && *at != '-' && *at != '.'))
			return FALSE;
	return TRUE;
}

static void name_column(const column *of, int index, WCHAR *out, int room)
{
	if (is_plain(of->name) && lstrlenW(of->name) < room)
		lstrcpyW(out, of->name);
	else
		wsprintfW(out, L"c%d", index);
}

static DataTypeEnum plain_type(DataTypeEnum type)
{
	switch ((int)type) {
	case adChar: case adLongVarChar:
		return adVarChar;
	case adWChar: case adLongVarWChar: case adBSTR:
		return adVarWChar;
	case adBinary: case adLongVarBinary:
		return adVarBinary;
	}
	return type;
}

static void add_column(writer *into, const column *of, int index)
{
	WCHAR name[64];
	int each;
	name_column(of, index, name, ARRAYSIZE(name));
	add(into, L"\t\t<s:AttributeType");
	add_attribute(into, L"name", name);
	if (lstrcmpW(name, of->name))
		add_attribute(into, L"rs:name", of->name);
	add_number(into, L"rs:number", index + 1);
	if (of->attributes & (adFldIsNullable | adFldMayBeNull))
		add_attribute(into, L"rs:nullable", L"true");
	if (of->attributes & adFldMayDefer)
		add_attribute(into, L"rs:maydefer", L"true");
	if (of->attributes & adFldUpdatable)
		add_attribute(into, L"rs:write", L"true");
	if (of->attributes & adFldUnknownUpdatable)
		add_attribute(into, L"rs:writeunknown", L"true");
	add_attribute(into, L"rs:basecatalog", of->base_catalog);
	add_attribute(into, L"rs:baseschema", of->base_schema);
	add_attribute(into, L"rs:basetable", of->base_table);
	add_attribute(into, L"rs:basecolumn", of->base_name);
	if (of->key)
		add_attribute(into, L"rs:keycolumn", L"true");
	if (of->automatic)
		add_attribute(into, L"rs:autoincrement", L"true");
	add(into, L">\r\n\t\t\t<s:datatype");
	for (each = 0; each < (int)ARRAYSIZE(types) - 1 && types[each].type != plain_type(of->type); ++each)
		;
	add_attribute(into, L"dt:type", types[each].kind);
	add_attribute(into, L"rs:dbtype", types[each].detail);
	add_number(into, L"dt:maxLength", (LONG)of->size);
	if (of->type == adNumeric || of->type == adDecimal || of->type == adVarNumeric)
		add_number(into, L"rs:scale", of->scale);
	if (of->precision && of->precision != 255)
		add_number(into, L"rs:precision", of->precision);
	if (of->attributes & adFldLong || of->type == adLongVarChar || of->type == adLongVarWChar || of->type == adLongVarBinary)
		add_attribute(into, L"rs:long", L"true");
	if (of->attributes & adFldFixed || of->type == adChar || of->type == adWChar || of->type == adBinary)
		add_attribute(into, L"rs:fixedlength", L"true");
	add(into, L"/>\r\n\t\t</s:AttributeType>\r\n");
}

static void add_value(writer *into, const column *of, const VARIANT *value)
{
	static const WCHAR digits[] = L"0123456789abcdef";
	SYSTEMTIME when;
	WCHAR text[48];
	VARIANT turned;
	ULONG index;
	VariantInit(&turned);
	if (V_VT(value) == (VT_ARRAY | VT_UI1)) {
		const BYTE *const bytes = V_ARRAY(value)->pvData;
		for (index = 0; index < V_ARRAY(value)->rgsabound[0].cElements; ++index) {
			const WCHAR pair[2] = {digits[bytes[index] >> 4], digits[bytes[index] & 15]};
			add_length(into, pair, 2);
		}
	} else if (V_VT(value) == VT_DATE && VariantTimeToSystemTime(V_DATE(value), &when)) {
		if (of->type == adDBDate)
			wsprintfW(text, L"%04d-%02d-%02d", when.wYear, when.wMonth, when.wDay);
		else if (of->type == adDBTime)
			wsprintfW(text, L"%02d:%02d:%02d", when.wHour, when.wMinute, when.wSecond);
		else
			wsprintfW(text, L"%04d-%02d-%02dT%02d:%02d:%02d", when.wYear, when.wMonth, when.wDay, when.wHour, when.wMinute, when.wSecond);
		add(into, text);
	} else if (V_VT(value) == VT_BOOL) {
		add(into, V_BOOL(value) ? L"True" : L"False");
	} else if (SUCCEEDED(VariantChangeTypeEx(&turned, (VARIANT *)value, MAKELCID(MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), SORT_DEFAULT),
		VARIANT_NOUSEROVERRIDE, VT_BSTR))) {
		add_escaped(into, V_BSTR(&turned), SysStringLen(V_BSTR(&turned)));
	}
	VariantClear(&turned);
}

/* A row; of one that changed only what is not as it was, and by name what became nothing. */
static void add_row(writer *into, const table *of, const VARIANT *values, const VARIANT *before)
{
	WCHAR name[64], empty[1024] = L"";
	int index;
	add(into, L"\t<z:row");
	for (index = 0; index < of->column_count; ++index) {
		name_column(of->columns + index, index, name, ARRAYSIZE(name));
		if (before && !compare_values(values + index, before + index))
			continue;
		if (V_VT(values + index) == VT_NULL || V_VT(values + index) == VT_EMPTY) {
			if (before && lstrlenW(empty) + lstrlenW(name) + 2 < (int)ARRAYSIZE(empty)) {
				if (*empty)
					lstrcatW(empty, L" ");
				lstrcatW(empty, name);
			}
			continue;
		}
		add(into, L" ");
		add(into, name);
		add(into, L"='");
		add_value(into, of->columns + index, values + index);
		add(into, L"'");
	}
	if (*empty)
		add_attribute(into, L"rs:forcenull", empty);
	add(into, L"/>\r\n");
}

static void add_record(writer *into, const table *of, const record *row)
{
	if (row->status & adRecDeleted) {
		add(into, L"\t<rs:delete>\r\n");
		add_row(into, of, row->before ? row->before : row->now, NULL);
		add(into, L"\t</rs:delete>\r\n");
	} else if (row->status & adRecNew) {
		add(into, L"\t<rs:insert>\r\n");
		add_row(into, of, row->now, NULL);
		add(into, L"\t</rs:insert>\r\n");
	} else if (row->status & adRecModified && row->before) {
		add(into, L"\t<rs:update>\r\n\t<rs:original>\r\n");
		add_row(into, of, row->before, NULL);
		add(into, L"\t</rs:original>\r\n");
		add_row(into, of, row->now, row->before);
		add(into, L"\t</rs:update>\r\n");
	} else {
		add_row(into, of, row->now, NULL);
	}
}

HRESULT save_recordset(recordset *self, IStream *into)
{
	const table *const of = self->data;
	writer out = {0};
	HRESULT status;
	BOOL there;
	int index;
	if (FAILED(status = recordset_reach(self, 0x7fffffff, &there)))
		return status;
	table_describe(self->data);
	add(&out, L"<xml xmlns:s='uuid:BDC6E3F0-6DA3-11d1-A2A3-00AA00C14882'\r\n\txmlns:dt='uuid:C2F41010-65B3-11d1-A29F-00AA00C14882'\r\n"
		L"\txmlns:rs='urn:schemas-microsoft-com:rowset'\r\n\txmlns:z='#RowsetSchema'>\r\n<s:Schema id='RowsetSchema'>\r\n"
		L"\t<s:ElementType name='row' content='eltOnly' rs:updatable='true'>\r\n");
	for (index = 0; index < of->column_count; ++index)
		add_column(&out, of->columns + index, index);
	add(&out, L"\t\t<s:extends type='rs:rowbase'/>\r\n\t</s:ElementType>\r\n</s:Schema>\r\n<rs:data>\r\n");
	for (index = 0; index < self->view.count; ++index)
		add_record(&out, of, of->records[self->view.order[index]]);
	/* Those that wait to be deleted are in no view. */
	for (index = 0; index < of->count; ++index)
		if (of->records[index]->removed && of->records[index]->status == adRecDeleted)
			add_record(&out, of, of->records[index]);
	add(&out, L"</rs:data>\r\n</xml>\r\n");
	status = out.failed ? E_OUTOFMEMORY : S_OK;
	if (SUCCEEDED(status) && !stream_take_text(into, out.text, (UINT)out.length)) {
		const int length = WideCharToMultiByte(CP_UTF8, 0, out.text, (int)out.length, NULL, 0, NULL, NULL);
		char *const bytes = allocate(max(length, 1));
		ULONG written = 0;
		if (bytes) {
			WideCharToMultiByte(CP_UTF8, 0, out.text, (int)out.length, bytes, length, NULL, NULL);
			status = IStream_Write(into, bytes, length, &written);
			if (SUCCEEDED(status) && written != (ULONG)length)
				status = fail(adErrWriteFile);
			release_memory(bytes);
		} else {
			status = E_OUTOFMEMORY;
		}
	}
	release_memory(out.text);
	return status;
}

/* reading */

typedef struct {
	table *into;
	/* What each column is called in the rows. */
	WCHAR **names;
	int name_count;
	/* What the rows that come are: new, deleted, changed, or what a changed one was. */
	LONG state;
	BOOL original;
	record *changed;
} loader;

static BOOL is_true(const WCHAR *text) { return !lstrcmpiW(text, L"true") || !lstrcmpW(text, L"1"); }

static void set_copy(WCHAR **into, const WCHAR *text)
{
	release_memory(*into);
	*into = copy_text(text);
}

static HRESULT begin_column(loader *self, const WCHAR *name)
{
	WCHAR **const grown = allocate((self->name_count + 1) * sizeof *grown);
	HRESULT status;
	if (!grown)
		return E_OUTOFMEMORY;
	CopyMemory(grown, self->names, self->name_count * sizeof *grown);
	release_memory(self->names);
	self->names = grown;
	if (FAILED(status = table_column(self->into, name, adVarWChar, 0, 0)))
		return status;
	return (grown[self->name_count++] = copy_text(name)) ? S_OK : E_OUTOFMEMORY;
}

/* An attribute of a column or of its type; both may stand in either element. */
static void describe_column(column *of, const WCHAR *name, const WCHAR *value, WCHAR *type, WCHAR *detail)
{
	const struct {
		const WCHAR *name;
		LONG attribute;
	} flags[] = {{L"nullable", adFldIsNullable | adFldMayBeNull}, {L"maydefer", adFldMayDefer}, {L"write", adFldUpdatable}, {L"writeunknown", adFldUnknownUpdatable},
		{L"long", adFldLong}, {L"fixedlength", adFldFixed}};
	int index;
	for (index = 0; index < (int)ARRAYSIZE(flags); ++index)
		if (!lstrcmpW(name, flags[index].name) && is_true(value))
			of->attributes |= flags[index].attribute;
	if (!lstrcmpW(name, L"type"))
		lstrcpynW(type, value, 32);
	else if (!lstrcmpW(name, L"dbtype"))
		lstrcpynW(detail, value, 32);
	else if (!lstrcmpW(name, L"maxLength"))
		of->size = StrToIntW(value);
	else if (!lstrcmpW(name, L"precision"))
		of->precision = (BYTE)StrToIntW(value);
	else if (!lstrcmpW(name, L"scale"))
		of->scale = (BYTE)StrToIntW(value);
	else if (!lstrcmpW(name, L"basecatalog"))
		set_copy(&of->base_catalog, value);
	else if (!lstrcmpW(name, L"baseschema"))
		set_copy(&of->base_schema, value);
	else if (!lstrcmpW(name, L"basetable"))
		set_copy(&of->base_table, value);
	else if (!lstrcmpW(name, L"basecolumn"))
		set_copy(&of->base_name, value);
	else if (!lstrcmpW(name, L"keycolumn"))
		of->key = is_true(value);
	else if (!lstrcmpW(name, L"autoincrement"))
		of->automatic = is_true(value);
}

static void settle_type(column *of, const WCHAR *type, const WCHAR *detail)
{
	const BOOL is_long = (of->attributes & adFldLong) != 0, fixed = (of->attributes & adFldFixed) != 0;
	int index;
	if (!*type)
		return;
	for (index = 0; index < (int)ARRAYSIZE(types) - 1; ++index)
		if (!lstrcmpW(types[index].kind, type) && (!types[index].detail || !lstrcmpW(types[index].detail, detail)))
			break;
	of->type = types[index].type;
	if (of->type == adVarWChar)
		of->type = is_long ? adLongVarWChar : fixed ? adWChar : adVarWChar;
	else if (of->type == adVarChar)
		of->type = is_long ? adLongVarChar : fixed ? adChar : adVarChar;
	else if (of->type == adVarBinary)
		of->type = is_long ? adLongVarBinary : fixed ? adBinary : adVarBinary;
}

static int read_digits(const WCHAR **at, int most)
{
	int value = 0;
	for (; most && **at >= '0' && **at <= '9'; --most)
		value = value * 10 + *(*at)++ - '0';
	return value;
}

static BOOL read_date(const WCHAR *text, DATE *out)
{
	SYSTEMTIME when = {1899, 12, 0, 30};
	const BOOL dated = StrChrW(text, '-') != NULL;
	if (dated) {
		when.wYear = read_digits(&text, 4);
		text += *text == '-';
		when.wMonth = read_digits(&text, 2);
		text += *text == '-';
		when.wDay = read_digits(&text, 2);
		text += *text == 'T' || *text == ' ';
	}
	when.wHour = read_digits(&text, 2);
	text += *text == ':';
	when.wMinute = read_digits(&text, 2);
	text += *text == ':';
	when.wSecond = read_digits(&text, 2);
	return SystemTimeToVariantTime(&when, out);
}

static int read_nibble(WCHAR digit)
{
	return digit >= '0' && digit <= '9' ? digit - '0' : digit >= 'a' && digit <= 'f' ? digit - 'a' + 10 : digit >= 'A' && digit <= 'F' ? digit - 'A' + 10 : 0;
}

static HRESULT read_value(const column *of, const WCHAR *text, UINT length, VARIANT *out)
{
	VARIANT given;
	HRESULT status;
	UINT index;
	VariantInit(out);
	switch ((int)of->type) {
	case adBinary: case adVarBinary: case adLongVarBinary:
		if (!(V_ARRAY(out) = SafeArrayCreateVector(VT_UI1, 0, length / 2)))
			return E_OUTOFMEMORY;
		V_VT(out) = VT_ARRAY | VT_UI1;
		for (index = 0; index + 1 < length; index += 2)
			((BYTE *)V_ARRAY(out)->pvData)[index / 2] = (BYTE)(read_nibble(text[index]) << 4 | read_nibble(text[index + 1]));
		return S_OK;
	case adDate: case adDBDate: case adDBTime: case adDBTimeStamp: case adFileTime:
		V_VT(out) = VT_DATE;
		return read_date(text, &V_DATE(out)) ? S_OK : fail(adErrDataConversion);
	case adBoolean:
		V_VT(out) = VT_BOOL;
		V_BOOL(out) = is_true(text) || !lstrcmpW(text, L"-1") ? VARIANT_TRUE : VARIANT_FALSE;
		return S_OK;
	}
	V_VT(&given) = VT_BSTR;
	if (!(V_BSTR(&given) = SysAllocStringLen(text, length)))
		return E_OUTOFMEMORY;
	/* Numbers have a point in every country. */
	if (of->type == adSingle || of->type == adDouble || of->type == adCurrency || of->type == adDecimal || of->type == adNumeric || of->type == adVarNumeric) {
		const VARTYPE as = of->type == adSingle ? VT_R4 : of->type == adDouble ? VT_R8 : of->type == adCurrency ? VT_CY : VT_DECIMAL;
		status = VariantChangeTypeEx(out, &given, MAKELCID(MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), SORT_DEFAULT), VARIANT_NOUSEROVERRIDE, as);
	} else {
		column as = *of;
		as.size = 0;
		status = fit_value(&as, &given, out);
	}
	VariantClear(&given);
	return status;
}

static int name_place(const loader *self, const WCHAR *name, int length)
{
	int index;
	for (index = 0; index < self->name_count; ++index)
		if (lstrlenW(self->names[index]) == length && !StrCmpNW(self->names[index], name, length))
			return index;
	return -1;
}

static HRESULT load_attributes(loader *self, IXmlReader *from, HRESULT (*what)(loader *self, void *context, const WCHAR *name, const WCHAR *value, UINT length),
	void *context)
{
	HRESULT moved, status = S_OK;
	for (moved = IXmlReader_MoveToFirstAttribute(from); moved == S_OK && SUCCEEDED(status); moved = IXmlReader_MoveToNextAttribute(from)) {
		const WCHAR *name, *value;
		UINT length;
		if (SUCCEEDED(status = IXmlReader_GetLocalName(from, &name, NULL)) && SUCCEEDED(status = IXmlReader_GetValue(from, &value, &length)))
			status = what(self, context, name, value, length);
	}
	IXmlReader_MoveToElement(from);
	return status;
}

typedef struct {
	WCHAR type[32], detail[32];
	int named;
} type_names;

static HRESULT on_column(loader *self, void *context, const WCHAR *name, const WCHAR *value, UINT length)
{
	type_names *const names = context;
	table *const into = self->into;
	/* The name comes twice when that of the column is none of XML; the second is its own. */
	if (!lstrcmpW(name, L"name")) {
		if (!names->named++)
			return begin_column(self, value);
		release_memory(into->columns[into->column_count - 1].name);
		return (into->columns[into->column_count - 1].name = copy_text(value)) ? S_OK : E_OUTOFMEMORY;
	}
	if (into->column_count)
		describe_column(into->columns + into->column_count - 1, name, value, names->type, names->detail);
	return S_OK;
}

static HRESULT on_value(loader *self, void *context, const WCHAR *name, const WCHAR *value, UINT length)
{
	VARIANT *const values = context, read;
	HRESULT status;
	int place;
	if (!lstrcmpW(name, L"forcenull")) {
		while (*value) {
			const WCHAR *const end = StrChrW(value, ' ');
			const int size = end ? (int)(end - value) : lstrlenW(value);
			if ((place = name_place(self, value, size)) >= 0) {
				VariantClear(values + place);
				V_VT(values + place) = VT_NULL;
			}
			value += size + (end != NULL);
		}
		return S_OK;
	}
	if ((place = name_place(self, name, lstrlenW(name))) < 0)
		return S_OK;
	if (FAILED(status = read_value(self->into->columns + place, value, length, &read)))
		return status;
	VariantClear(values + place);
	values[place] = read;
	return S_OK;
}

static HRESULT load_row(loader *self, IXmlReader *from)
{
	record *row = self->state == adRecModified && !self->original ? self->changed : NULL;
	/* What a changed row has now is what it had with some values replaced. */
	const BOOL second = row != NULL;
	if (!second && !(row = table_append(self->into)))
		return E_OUTOFMEMORY;
	if (second && !(row->before = copy_values(row->now, self->into->column_count)))
		return E_OUTOFMEMORY;
	self->changed = self->original ? row : NULL;
	row->status = self->state;
	if (self->state == adRecDeleted) {
		row->removed = TRUE;
		++self->into->removals;
	}
	return load_attributes(self, from, on_value, row->now);
}

static HRESULT load_nodes(loader *self, IXmlReader *from)
{
	type_names names = {L"", L"", 0};
	HRESULT status;
	XmlNodeType type;
	while ((status = IXmlReader_Read(from, &type)) == S_OK) {
		const WCHAR *name;
		const BOOL begins = type == XmlNodeType_Element;
		if (!begins && type != XmlNodeType_EndElement)
			continue;
		if (FAILED(status = IXmlReader_GetLocalName(from, &name, NULL)))
			return status;
		if (!lstrcmpW(name, L"AttributeType") && begins) {
			ZeroMemory(&names, sizeof names);
			status = load_attributes(self, from, on_column, &names);
			if (SUCCEEDED(status) && self->into->column_count)
				settle_type(self->into->columns + self->into->column_count - 1, names.type, names.detail);
		} else if (!lstrcmpW(name, L"datatype") && begins && self->into->column_count) {
			names.named = 1;
			status = load_attributes(self, from, on_column, &names);
			settle_type(self->into->columns + self->into->column_count - 1, names.type, names.detail);
		} else if (!lstrcmpW(name, L"insert")) {
			self->state = begins ? adRecNew : adRecUnmodified;
		} else if (!lstrcmpW(name, L"delete")) {
			self->state = begins ? adRecDeleted : adRecUnmodified;
		} else if (!lstrcmpW(name, L"update")) {
			self->state = begins ? adRecModified : adRecUnmodified;
		} else if (!lstrcmpW(name, L"original")) {
			self->original = begins;
		} else if (!lstrcmpW(name, L"row") && begins) {
			status = load_row(self, from);
		}
		if (FAILED(status))
			return status;
	}
	return FAILED(status) ? fail(adErrReadFile) : S_OK;
}

HRESULT load_recordset(recordset *self, IStream *from)
{
	loader load = {0};
	IXmlReader *reader;
	HRESULT status = CreateXmlReader(&reader_iid, (void **)&reader, NULL);
	int index;
	if (FAILED(status))
		return status;
	load.state = adRecUnmodified;
	if (!(load.into = table_new()))
		status = E_OUTOFMEMORY;
	else if (SUCCEEDED(status = IXmlReader_SetInput(reader, (IUnknown *)from)))
		status = load_nodes(&load, reader);
	IXmlReader_Release(reader);
	for (index = 0; index < load.name_count; ++index)
		release_memory(load.names[index]);
	release_memory(load.names);
	if (SUCCEEDED(status) && !load.into->column_count)
		status = fail(adErrReadFile);
	if (FAILED(status)) {
		table_drop(load.into);
		return status;
	}
	load.into->described = TRUE;
	self->cursor = adOpenStatic;
	self->location = adUseClient;
	return recordset_hold(self, load.into);
}
