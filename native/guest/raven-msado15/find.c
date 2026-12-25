/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msado15 component: conditions on rows, as Filter and Find take them, and the order of Sort. */
#include "ado.h"

typedef enum { TEST_EQUAL, TEST_OTHER, TEST_BELOW, TEST_ABOVE, TEST_NOT_ABOVE, TEST_NOT_BELOW, TEST_LIKE, BOTH, EITHER } operation;

struct criteria {
	operation what;
	criteria *left, *right;
	int column;
	VARIANT value;
};

typedef struct {
	const table *over;
	const WCHAR *at;
	int depth;
} reader;

int find_column(const table *in, const WCHAR *name, int length)
{
	int index;
	for (index = 0; index < in->column_count; ++index)
		if (lstrlenW(in->columns[index].name) == length &&
			CompareStringW(LOCALE_INVARIANT, NORM_IGNORECASE, in->columns[index].name, length, name, length) == CSTR_EQUAL)
			return index;
	return -1;
}

static void skip_spaces(const WCHAR **at)
{
	while (**at == ' ' || **at == '\t' || **at == '\r' || **at == '\n')
		++*at;
}

/* A name, bare or in brackets. */
static int read_column(const table *over, const WCHAR **at)
{
	const WCHAR *from;
	int length = 0;
	skip_spaces(at);
	if (**at == '[') {
		for (from = ++*at; (*at)[length] && (*at)[length] != ']'; ++length)
			;
		*at += length + ((*at)[length] == ']');
	} else {
		for (from = *at; IsCharAlphaNumericW((*at)[length]) || (*at)[length] == '_' || (*at)[length] == '#' || (*at)[length] == '$' || (*at)[length] == '.'; ++length)
			;
		*at += length;
	}
	return find_column(over, from, length);
}

static BOOL read_word(const WCHAR **at, const WCHAR *word)
{
	const int length = lstrlenW(word);
	skip_spaces(at);
	if (CompareStringW(LOCALE_INVARIANT, NORM_IGNORECASE, *at, min(length, lstrlenW(*at)), word, length) != CSTR_EQUAL || IsCharAlphaNumericW((*at)[length]))
		return FALSE;
	*at += length;
	return TRUE;
}

static BOOL read_operation(const WCHAR **at, operation *out)
{
	static const struct {
		const WCHAR *text;
		operation what;
	} known[] = {{L"<>", TEST_OTHER}, {L"!=", TEST_OTHER}, {L"<=", TEST_NOT_ABOVE}, {L">=", TEST_NOT_BELOW}, {L"=", TEST_EQUAL}, {L"<", TEST_BELOW}, {L">", TEST_ABOVE}};
	int index;
	skip_spaces(at);
	for (index = 0; index < (int)ARRAYSIZE(known); ++index) {
		const int length = lstrlenW(known[index].text);
		if (CompareStringOrdinal(*at, min(length, lstrlenW(*at)), known[index].text, length, FALSE) == CSTR_EQUAL) {
			*at += length;
			*out = known[index].what;
			return TRUE;
		}
	}
	*out = TEST_LIKE;
	return read_word(at, L"LIKE");
}

/* 'a text', #a date#, or a word such as a number, True or Null. */
static BOOL read_value(const WCHAR **at, VARIANT *out)
{
	WCHAR quote, *into;
	const WCHAR *from;
	int length = 0;
	BOOL truth;
	VariantInit(out);
	skip_spaces(at);
	quote = **at;
	if (quote == '\'' || quote == '"' || quote == '#') {
		from = ++*at;
		while (from[length] && (from[length] != quote || (quote != '#' && from[length + 1] == quote)))
			length += from[length] == quote ? 2 : 1;
		if (!from[length] || !(V_BSTR(out) = SysAllocStringLen(NULL, length)))
			return FALSE;
		V_VT(out) = VT_BSTR;
		*at += length + 1;
		for (into = V_BSTR(out); length > 0; --length, ++from) {
			*into++ = *from;
			if (*from == quote && quote != '#') {
				++from;
				--length;
			}
		}
		*into = 0;
		if (into != V_BSTR(out) + SysStringLen(V_BSTR(out))) {
			const BSTR shorter = SysAllocString(V_BSTR(out));
			SysFreeString(V_BSTR(out));
			V_BSTR(out) = shorter;
		}
		if (quote == '#' && FAILED(VariantChangeTypeEx(out, out, MAKELCID(MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), SORT_DEFAULT), 0, VT_DATE)))
			return FALSE;
		return V_VT(out) != VT_BSTR || V_BSTR(out);
	}
	if (read_word(at, L"NULL")) {
		V_VT(out) = VT_NULL;
		return TRUE;
	}
	if ((truth = read_word(at, L"TRUE")) || read_word(at, L"FALSE")) {
		V_VT(out) = VT_BOOL;
		V_BOOL(out) = truth ? VARIANT_TRUE : VARIANT_FALSE;
		return TRUE;
	}
	for (from = *at; from[length] && from[length] != ' ' && from[length] != ')' && from[length] != '\t'; ++length)
		;
	if (!length || !(V_BSTR(out) = SysAllocStringLen(from, length)))
		return FALSE;
	V_VT(out) = VT_BSTR;
	*at += length;
	/* Numbers are written the same way everywhere. */
	return SUCCEEDED(VariantChangeTypeEx(out, out, MAKELCID(MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), SORT_DEFAULT), 0, VT_R8));
}

void criteria_free(criteria *self)
{
	if (!self)
		return;
	criteria_free(self->left);
	criteria_free(self->right);
	VariantClear(&self->value);
	release_memory(self);
}

static criteria *read_either(reader *from);
