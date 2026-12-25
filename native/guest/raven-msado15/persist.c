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
