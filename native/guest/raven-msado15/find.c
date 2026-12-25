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

static criteria *read_test(reader *from)
{
	criteria *made;
	skip_spaces(&from->at);
	if (*from->at == '(') {
		if (from->depth > 64)
			return NULL;
		++from->at;
		++from->depth;
		made = read_either(from);
		--from->depth;
		skip_spaces(&from->at);
		if (made && *from->at == ')') {
			++from->at;
			return made;
		}
		criteria_free(made);
		return NULL;
	}
	if (!(made = allocate(sizeof *made)))
		return NULL;
	if ((made->column = read_column(from->over, &from->at)) >= 0 && read_operation(&from->at, &made->what) && read_value(&from->at, &made->value)) {
		column as = from->over->columns[made->column];
		VARIANT fitted;
		if (made->what == TEST_LIKE)
			return V_VT(&made->value) == VT_BSTR || SUCCEEDED(VariantChangeType(&made->value, &made->value, 0, VT_BSTR)) ? made : (criteria_free(made), NULL);
		as.size = 0;
		if (SUCCEEDED(fit_value(&as, &made->value, &fitted))) {
			VariantClear(&made->value);
			made->value = fitted;
			return made;
		}
	}
	criteria_free(made);
	return NULL;
}

static criteria *join(operation what, criteria *left, criteria *right)
{
	criteria *const made = left && right ? allocate(sizeof *made) : NULL;
	if (!made) {
		criteria_free(left);
		criteria_free(right);
		return NULL;
	}
	made->what = what;
	made->left = left;
	made->right = right;
	return made;
}

static criteria *read_both(reader *from)
{
	criteria *made = read_test(from);
	while (made && read_word(&from->at, L"AND"))
		made = join(BOTH, made, read_test(from));
	return made;
}

static criteria *read_either(reader *from)
{
	criteria *made = read_both(from);
	while (made && read_word(&from->at, L"OR"))
		made = join(EITHER, made, read_both(from));
	return made;
}

HRESULT criteria_parse(const table *over, const WCHAR *text, criteria **out)
{
	reader from = {over, text, 0};
	*out = read_either(&from);
	skip_spaces(&from.at);
	if (*out && !*from.at)
		return S_OK;
	criteria_free(*out);
	*out = NULL;
	return fail(adErrInvalidArgument);
}

int compare_values(const VARIANT *one, const VARIANT *other)
{
	const BOOL none = V_VT(one) == VT_NULL || V_VT(one) == VT_EMPTY, neither = V_VT(other) == VT_NULL || V_VT(other) == VT_EMPTY;
	HRESULT found;
	if (none || neither)
		return neither - none;
	if (V_VT(one) == VT_BSTR && V_VT(other) == VT_BSTR)
		return CompareStringW(LOCALE_USER_DEFAULT, NORM_IGNORECASE, V_BSTR(one), SysStringLen(V_BSTR(one)), V_BSTR(other), SysStringLen(V_BSTR(other))) - CSTR_EQUAL;
	if (V_VT(one) == (VT_ARRAY | VT_UI1) && V_VT(other) == (VT_ARRAY | VT_UI1)) {
		const ULONG first = V_ARRAY(one)->rgsabound[0].cElements, second = V_ARRAY(other)->rgsabound[0].cElements;
		const int order = memcmp(V_ARRAY(one)->pvData, V_ARRAY(other)->pvData, min(first, second));
		return order ? order : first < second ? -1 : first > second;
	}
	found = VarCmp((VARIANT *)one, (VARIANT *)other, LOCALE_USER_DEFAULT, 0);
	return found == (HRESULT)VARCMP_LT ? -1 : found == (HRESULT)VARCMP_GT ? 1 : 0;
}
