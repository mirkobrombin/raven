/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Readable forms of the names the Microsoft C++ compiler gives functions, data and types.
 *
 * A type is written around the thing declared: the declarator "*x" of a pointer goes inside the type it points to. The return type of a
 * function comes before its arguments in a decorated name but around them in C++, so it is read with a mark where the function goes. */
#include "undecorate.h"

#define HOLE '\1'
#define KEPT 10

typedef struct reader {
	const char *at;
	char *room, *end;
	unsigned flags;
	int failed, depth;
	const char *names[KEPT], *types[KEPT];
	int name_count, type_count;
} reader;

static const char *read_type(reader *r, const char *inner);
static const char *read_symbol(reader *r);
static const char *read_scoped(reader *r, const char *last);

static size_t length_of(const char *text)
{
	size_t length = 0;
	while (text[length])
		++length;
	return length;
}

static const char *fail(reader *r)
{
	r->failed = 1;
	return "";
}

static const char *joined(reader *r, const char *const *parts, int count)
{
	char *const start = r->room;
	for (int i = 0; i < count; ++i)
		for (const char *from = parts[i]; *from; ++from) {
			if (r->room + 1 >= r->end)
				return fail(r);
			*r->room++ = *from;
		}
	if (r->room >= r->end)
		return fail(r);
	*r->room++ = 0;
	return start;
}

#define JOIN(r, ...) joined(r, (const char *const[]){__VA_ARGS__}, (int)(sizeof((const char *const[]){__VA_ARGS__}) / sizeof(char *)))

/* Puts a text where a mark was left in another. */
static const char *filled(reader *r, const char *text, const char *inner)
{
	char *const start = r->room;
	for (; *text; ++text)
		for (const char *from = *text == HOLE ? inner : (const char[]){*text, 0}; *from; ++from) {
			if (r->room + 1 >= r->end)
				return fail(r);
			*r->room++ = *from;
		}
	if (r->room >= r->end)
		return fail(r);
	*r->room++ = 0;
	return start;
}

static int take(reader *r, char wanted)
{
	if (*r->at != wanted)
		return 0;
	++r->at;
	return 1;
}

static int take_text(reader *r, const char *wanted)
{
	size_t i = 0;
	for (; wanted[i]; ++i)
		if (r->at[i] != wanted[i])
			return 0;
	r->at += i;
	return 1;
}

static void keep_name(reader *r, const char *name)
{
	if (r->name_count < KEPT)
		r->names[r->name_count++] = name;
}

/* A keyword of the compiler's own, with or without its underscores. */
static const char *keyword(const reader *r, const char *word)
{
	return r->flags & UNDECORATE_NO_KEYWORDS ? "" : r->flags & UNDECORATE_NO_UNDERSCORES ? word + 2 : word;
}

static const char *decimal(reader *r, unsigned long long value, int negative)
{
	char digits[24];
	int at = sizeof digits;
	digits[--at] = 0;
	do
		digits[--at] = (char)('0' + value % 10);
	while (value /= 10);
	if (negative)
		digits[--at] = '-';
	return JOIN(r, digits + at);
}

/* A digit is a number from 1 to 10; larger ones are written with the letters A to P for hexadecimal digits, up to an @. */
static unsigned long long read_number(reader *r, int *negative)
{
	unsigned long long value = 0;
	*negative = take(r, '?');
	if (*r->at >= '0' && *r->at <= '9')
		return (unsigned long long)(*r->at++ - '0') + 1;
	for (; *r->at >= 'A' && *r->at <= 'P'; ++r->at)
		value = value * 16 + (unsigned long long)(*r->at - 'A');
	if (!take(r, '@'))
		fail(r);
	return value;
}

static const char *read_number_text(reader *r)
{
	int negative;
	const unsigned long long value = read_number(r, &negative);
	return decimal(r, value, negative);
}

static const char *read_identifier(reader *r)
{
	char *const start = r->room;
	if (!*r->at || *r->at == '@')
		return fail(r);
	while (*r->at && *r->at != '@') {
		if (r->room + 1 >= r->end)
			return fail(r);
		*r->room++ = *r->at++;
	}
	if (!take(r, '@') || r->room >= r->end)
		return fail(r);
	*r->room++ = 0;
	return start;
}

static const char *read_template_arguments(reader *r)
{
	const char *text = "";
	int first = 1;
	while (!r->failed && !take(r, '@')) {
		const char *one;
		if (!*r->at)
			return fail(r);
		if (take_text(r, "$$$V") || take_text(r, "$$V") || take_text(r, "$$Z") || take_text(r, "$S"))
			continue;
		if (take_text(r, "$0"))
			one = read_number_text(r);
		else if (take_text(r, "$1"))
			one = *r->at == '@' ? (++r->at, "0") : JOIN(r, "&", read_symbol(r));
		else if (take_text(r, "$E"))
			one = read_symbol(r);
		else if (take_text(r, "$D"))
			one = JOIN(r, "`template-parameter", read_number_text(r), "'");
		else if (take_text(r, "$Q"))
			one = JOIN(r, "`non-type-template-parameter", read_number_text(r), "'");
		else if (r->at[0] == '$' && (r->at[1] == 'F' || r->at[1] == 'G')) {
			const int count = r->at[1] == 'F' ? 2 : 3;
			r->at += 2;
			one = JOIN(r, "{", read_number_text(r));
			for (int i = 1; i < count; ++i)
				one = JOIN(r, one, ",", read_number_text(r));
			one = JOIN(r, one, "}");
		} else if (r->at[0] == '$' && r->at[1] >= 'H' && r->at[1] <= 'J') {
			const int count = r->at[1] - 'H' + 1;
			r->at += 2;
			one = JOIN(r, "{", read_symbol(r));
			for (int i = 0; i < count; ++i)
				one = JOIN(r, one, ",", read_number_text(r));
			one = JOIN(r, one, "}");
		} else
			one = read_type(r, "");
		text = first ? one : JOIN(r, text, ",", one);
		first = 0;
	}
	return text;
}

static const char *read_template(reader *r)
{
	/* The names and types inside are counted on their own. */
	const reader outer = *r;
	const char *name, *arguments, *text;
	r->name_count = r->type_count = 0;
	if (take(r, '?')) {
		--r->at;
		name = read_scoped(r, NULL);
	} else {
		name = read_identifier(r);
		keep_name(r, name);
	}
	arguments = read_template_arguments(r);
	text = JOIN(r, name, "<", arguments, *arguments && arguments[length_of(arguments) - 1] == '>' ? " >" : ">");
	for (int i = 0; i < KEPT; ++i) {
		r->names[i] = outer.names[i];
		r->types[i] = outer.types[i];
	}
	r->name_count = outer.name_count;
	r->type_count = outer.type_count;
	return text;
}

/* One part of a qualified name, further out than the ones before it. */
static const char *read_scope(reader *r)
{
	const char *text;
	if (*r->at >= '0' && *r->at <= '9') {
		const int index = *r->at++ - '0';
		return index < r->name_count ? r->names[index] : fail(r);
	}
	if (take_text(r, "?$")) {
		text = read_template(r);
		keep_name(r, text);
		return text;
	}
	if (take_text(r, "?A")) {
		while (*r->at && *r->at != '@')
			++r->at;
		if (!take(r, '@'))
			return fail(r);
		text = "`anonymous namespace'";
		keep_name(r, text);
		return text;
	}
	if (take(r, '?')) {
		/* A block of a function, or the function itself. */
		if (*r->at == '?')
			return JOIN(r, "`", read_symbol(r), "'");
		return JOIN(r, "`", read_number_text(r), "'");
	}
	text = read_identifier(r);
	keep_name(r, text);
	return text;
}

/* The scopes around a name, from the innermost out, up to an @. */
static const char *read_scoped(reader *r, const char *last)
{
	const char *text = last ? last : "";
	while (!r->failed && !take(r, '@')) {
		if (!*r->at)
			return fail(r);
		const char *scope = read_scope(r);
		text = *text ? JOIN(r, scope, "::", text) : scope;
	}
	return text;
}

static const char *cv_text(char code)
{
	switch (code) {
	case 'B': case 'R': return "const";
	case 'C': case 'S': return "volatile";
	case 'D': case 'T': return "const volatile";
	}
	return "";
}

/* What stands before the code of the thing pointed to: 64-bit pointers, unaligned data, no aliases. */
static const char *read_pointer_kind(reader *r)
{
	const char *text = "";
	for (;; ++r->at) {
		const char *word = *r->at == 'E' ? "__ptr64" : *r->at == 'I' ? "__restrict" : *r->at == 'F' ? "__unaligned" : NULL;
		if (!word)
			return text;
		word = keyword(r, word);
		if (*word)
			text = JOIN(r, text, " ", word);
	}
}

static const char *read_convention(reader *r)
{
	static const char *const conventions[] = {"__cdecl", "__pascal", "__thiscall", "__stdcall", "__fastcall", "", "__clrcall", "__eabi", "__vectorcall"};
	const char code = *r->at;
	if (code == 'w') {
		++r->at;
		return keyword(r, "__regcall");
	}
	if (code < 'A' || code > 'R')
		return fail(r);
	++r->at;
	const char *word = conventions[(code - 'A') / 2];
	return *word ? keyword(r, word) : word;
}

static const char *read_arguments(reader *r)
{
	const char *text = "";
	int first = 1;
	if (take(r, 'X'))
		return "void";
	for (;;) {
		const char *one;
		if (r->failed || !*r->at)
			return fail(r);
		if (take(r, '@'))
			return text;
		if (take(r, 'Z'))
			return first ? "..." : JOIN(r, text, ",...");
		if (*r->at >= '0' && *r->at <= '9') {
			const int index = *r->at++ - '0';
			one = index < r->type_count ? r->types[index] : fail(r);
		} else {
			const char *const start = r->at;
			one = read_type(r, "");
			if (r->at - start > 1 && r->type_count < KEPT)
				r->types[r->type_count++] = one;
		}
		text = first ? one : JOIN(r, text, ",", one);
		first = 0;
	}
}

static const char *spaced(reader *r, const char *left, const char *right)
{
	return !*left ? right : !*right ? left : JOIN(r, left, " ", right);
}

/* The rest of a function's type: its convention, what it returns and what it takes. The declarator is what is called, of which the
 * pointers to functions come in brackets with the convention. */
static const char *read_function(reader *r, const char *declarator, const char *after, int pointer, int with_return)
{
	const char *convention = read_convention(r), *result, *arguments, *text;
	const int named = *declarator && !pointer;
	if (named && (r->flags & UNDECORATE_NO_LANGUAGE))
		convention = "";
	result = take(r, '@') ? "" : read_type(r, (const char[]){HOLE, 0});
	arguments = read_arguments(r);
	if (take_text(r, "_E"))
		after = JOIN(r, after, " noexcept");
	else if (!take(r, 'Z') && *r->at)
		return fail(r);
	text = pointer ? JOIN(r, "(", convention, declarator, ")") : spaced(r, convention, declarator);
	text = JOIN(r, text, "(", arguments, ")", after);
	return *result && with_return ? filled(r, result, text) : text;
}

static const char *read_array(reader *r, const char *inner)
{
	int negative;
	unsigned long long count = read_number(r, &negative);
	const char *bounds = "";
	while (count-- && !r->failed)
		bounds = JOIN(r, bounds, "[", read_number_text(r), "]");
	return read_type(r, *inner ? JOIN(r, "(", inner, ")", bounds) : bounds);
}

/* A pointer or a reference: its own qualifiers, then what it points to. */
static const char *read_pointer(reader *r, const char *sign, const char *own, const char *inner)
{
	const char *kind = read_pointer_kind(r), *declarator, *owner = "";
	const char code = *r->at;
	if (!code)
		return fail(r);
	++r->at;
	if (code == '6' || code == '7') {
		declarator = JOIN(r, sign, kind, *own ? " " : "", own, *inner && *inner != ' ' && (*kind || *own) ? " " : "", inner);
		return read_function(r, declarator, "", 1, 1);
	}
	if (code == '8' || code == '9') {
		owner = read_scoped(r, NULL);
		const char *self = read_pointer_kind(r);
		const char *cv = cv_text(*r->at++);
		declarator = JOIN(r, " ", owner, "::", sign, kind, *own ? " " : "", own, *inner ? " " : "", inner);
		return read_function(r, declarator, JOIN(r, cv, self), 1, 1);
	}
	if (code >= 'Q' && code <= 'T')
		owner = JOIN(r, read_scoped(r, NULL), "::");
	else if (code < 'A' || code > 'D')
		return fail(r);
	const char *cv = cv_text(code);
	declarator = JOIN(r, owner, sign, kind, *own ? " " : "", own, *inner ? " " : "", inner);
	/* The qualifiers of what is pointed to stand after its name, before the pointer. */
	if (take(r, 'Y'))
		return read_array(r, *cv ? JOIN(r, cv, " ", declarator) : declarator);
	return read_type(r, *cv ? JOIN(r, cv, " ", declarator) : declarator);
}

static const char *read_named(reader *r, const char *kind, const char *inner)
{
	const char *name = read_scoped(r, NULL);
	return spaced(r, r->flags & UNDECORATE_NO_KINDS ? name : JOIN(r, kind, " ", name), inner);
}

static const char *read_type(reader *r, const char *inner)
{
	static const char *const plain[] = {"signed char", "char", "unsigned char", "short", "unsigned short", "int", "unsigned int", "long", "unsigned long", NULL,
		"float", "double", "long double"};
	static const char *const extended[] = {"__int8", "unsigned __int8", "__int16", "unsigned __int16", "__int32", "unsigned __int32", "__int64", "unsigned __int64",
		"__int128", "unsigned __int128", "bool", NULL, "auto", "char8_t", NULL, "char16_t", "decltype(auto)", "char32_t", NULL, "wchar_t"};
	static const char *const enums[] = {"enum char", "enum unsigned char", "enum short", "enum unsigned short", "enum", "enum unsigned int", "enum long",
		"enum unsigned long"};
	const char code = *r->at;
	const char *text;
	if (r->failed || !code || ++r->depth > 64)
		return fail(r);
	++r->at;
	switch (code) {
	case 'A': text = read_pointer(r, "&", "", inner); break;
	case 'B': text = read_pointer(r, "&", "volatile", inner); break;
	case 'P': text = read_pointer(r, "*", "", inner); break;
	case 'Q': text = read_pointer(r, "*", "const", inner); break;
	case 'R': text = read_pointer(r, "*", "volatile", inner); break;
	case 'S': text = read_pointer(r, "*", "const volatile", inner); break;
	case 'T': text = read_named(r, "union", inner); break;
	case 'U': text = read_named(r, "struct", inner); break;
	case 'V': text = read_named(r, "class", inner); break;
	case 'W':
		if (*r->at < '0' || *r->at > '7')
			return fail(r);
		text = enums[*r->at++ - '0'];
		text = read_named(r, text, inner);
		break;
	case 'X': text = spaced(r, "void", inner); break;
	case 'Y': text = read_array(r, inner); break;
	case '?': {
		/* A type with qualifiers of its own, as functions return them. */
		read_pointer_kind(r);
		const char *cv = cv_text(*r->at);
		if (*r->at)
			++r->at;
		text = read_type(r, spaced(r, cv, inner));
		break;
	}
	case '_':
		if (*r->at == '$') {
			++r->at;
			text = read_type(r, JOIN(r, "__w64 ", inner));
			break;
		}
		if (*r->at < 'D' || *r->at > 'W' || !extended[*r->at - 'D'])
			return fail(r);
		text = extended[*r->at++ - 'D'];
		text = spaced(r, text, inner);
		break;
	case '$':
		if (take_text(r, "$Q"))
			text = read_pointer(r, "&&", "", inner);
		else if (take_text(r, "$R"))
			text = read_pointer(r, "&&", "volatile", inner);
		else if (take_text(r, "$A6") || take_text(r, "$A7"))
			text = read_function(r, inner, "", 0, 1);
		else if (take_text(r, "$A8@@")) {
			const char *self = read_pointer_kind(r);
			const char *cv = cv_text(*r->at++);
			text = read_function(r, inner, JOIN(r, cv, self), 0, 1);
		} else if (take_text(r, "$BY"))
			text = read_array(r, inner);
		else if (take_text(r, "$C")) {
			read_pointer_kind(r);
			const char *cv = cv_text(*r->at);
			if (*r->at)
				++r->at;
			text = read_type(r, *cv ? JOIN(r, cv, " ", inner) : inner);
		} else if (take_text(r, "$T"))
			text = spaced(r, "std::nullptr_t", inner);
		else if (take(r, 'D'))
			text = spaced(r, JOIN(r, "`template-parameter", read_number_text(r), "'"), inner);
		else
			return fail(r);
		break;
	default:
		if (code < 'C' || code > 'O' || !plain[code - 'C'])
			return fail(r);
		text = spaced(r, plain[code - 'C'], inner);
	}
	--r->depth;
	return text;
}

/* A name of the compiler's own: operators, constructors and the tables it makes. The scopes are read by the caller, except for the ones
 * that say more after them. */
enum { NAME_PLAIN, NAME_CONSTRUCTOR, NAME_DESTRUCTOR, NAME_CONVERSION, NAME_STRING, NAME_WHOLE, NAME_TYPE };

static const char *read_operator(reader *r, int *kind)
{
	static const char *const first[] = {"operator new", "operator delete", "operator=", "operator>>", "operator<<", "operator!", "operator==", "operator!="};
	static const char *const second[] = {"operator[]", NULL, "operator->", "operator*", "operator++", "operator--", "operator-", "operator+", "operator&",
		"operator->*", "operator/", "operator%", "operator<", "operator<=", "operator>", "operator>=", "operator,", "operator()", "operator~", "operator^", "operator|",
		"operator&&", "operator||", "operator*=", "operator+=", "operator-="};
	static const char *const assigned[] = {"operator/=", "operator%=", "operator>>=", "operator<<=", "operator&=", "operator|=", "operator^=", "`vftable'", "`vbtable'",
		"`vcall'"};
	static const char *const made[] = {"`typeof'", "`local static guard'", NULL, "`vbase destructor'", "`vector deleting destructor'",
		"`default constructor closure'", "`scalar deleting destructor'", "`vector constructor iterator'", "`vector destructor iterator'",
		"`vector vbase constructor iterator'", "`virtual displacement map'", "`eh vector constructor iterator'", "`eh vector destructor iterator'",
		"`eh vector vbase constructor iterator'", "`copy constructor closure'", NULL, NULL, NULL, "`local vftable'", "`local vftable constructor closure'",
		"operator new[]", "operator delete[]", NULL, "`placement delete closure'", "`placement delete[] closure'"};
	static const char *const later[] = {"`managed vector constructor iterator'", "`managed vector destructor iterator'", "`eh vector copy constructor iterator'",
		"`eh vector vbase copy constructor iterator'", NULL, NULL, "`vector copy constructor iterator'", "`vector vbase copy constructor iterator'",
		"`managed vector vbase copy constructor iterator'", "`local static thread guard'", NULL, "operator co_await", "operator<=>"};
	char code = *r->at;
	const char *text = NULL;
	if (!code)
		return fail(r);
	++r->at;
	*kind = NAME_PLAIN;
	if (code == '0' || code == '1') {
		*kind = code == '0' ? NAME_CONSTRUCTOR : NAME_DESTRUCTOR;
		return "";
	}
	if (code >= '2' && code <= '9')
		return first[code - '2'];
	if (code == 'B') {
		*kind = NAME_CONVERSION;
		return "operator ";
	}
	if (code >= 'A' && code <= 'Z')
		return second[code - 'A'];
	if (code != '_')
		return fail(r);
	code = *r->at;
	if (!code)
		return fail(r);
	++r->at;
	if (code >= '0' && code <= '9')
		return assigned[code - '0'];
	if (code == 'C') {
		*kind = NAME_STRING;
		return "`string'";
	}
	if (code == 'P')
		return JOIN(r, "`udt returning'", read_operator(r, kind));
	if (code == 'R') {
		code = *r->at;
		if (code < '0' || code > '4')
			return fail(r);
		++r->at;
		if (code == '0') {
			*kind = NAME_TYPE;
			return JOIN(r, read_type(r, ""), " `RTTI Type Descriptor'");
		}
		if (code == '1') {
			const char *numbers = read_number_text(r);
			for (int i = 0; i < 3; ++i)
				numbers = JOIN(r, numbers, ",", read_number_text(r));
			return JOIN(r, "`RTTI Base Class Descriptor at (", numbers, ")'");
		}
		return code == '2' ? "`RTTI Base Class Array'" : code == '3' ? "`RTTI Class Hierarchy Descriptor'" : "`RTTI Complete Object Locator'";
	}
	if (code == '_') {
		code = *r->at;
		if (code < 'A' || code > 'M')
			return fail(r);
		++r->at;
		if (code == 'E' || code == 'F') {
			*kind = NAME_WHOLE;
			if (*r->at == '?') {
				/* A name with its type has two marks after it. */
				text = read_symbol(r);
				take_text(r, "@@");
			} else
				text = read_scoped(r, NULL);
			return JOIN(r, code == 'E' ? "`dynamic initializer for '" : "`dynamic atexit destructor for '", text, "''");
		}
		if (code == 'K')
			return JOIN(r, "operator \"\" ", read_identifier(r));
		text = later[code - 'A'];
	} else if (code >= 'A' && code <= 'Y')
		text = made[code - 'A'];
	return text ? text : fail(r);
}

/* The innermost part of a name's scopes, for constructors: a template keeps its arguments. */
static const char *innermost(reader *r, const char *scopes)
{
	const char *start = scopes;
	int depth = 0, quoted = 0;
	for (const char *at = scopes; *at; ++at) {
		if (*at == '`')
			++quoted;
		else if (*at == '\'' && quoted)
			--quoted;
		else if (*at == '<')
			++depth;
		else if (*at == '>')
			--depth;
		else if (*at == ':' && at[1] == ':' && !depth && !quoted) {
			start = at + 2;
			++at;
		}
	}
	return JOIN(r, start);
}

static const char *access_text(const reader *r, int access)
{
	static const char *const words[] = {"private: ", "protected: ", "public: "};
	return r->flags & UNDECORATE_NO_ACCESS ? "" : words[access];
}

static const char *read_data(reader *r, const char *name)
{
	const char code = *r->at++;
	const char *text, *before = "";
	if (code <= '2')
		before = JOIN(r, access_text(r, code - '0'), r->flags & UNDECORATE_NO_MEMBER ? "" : "static ");
	const char sort = *r->at, *target = r->at + 1;
	while (*target == 'E' || *target == 'I' || *target == 'F')
		++target;
	const int to_function = sort >= 'P' && sort <= 'S' && *target == '6';
	text = read_type(r, to_function ? (const char[]){' ', HOLE, 0} : (const char[]){HOLE, 0});
	const char *kind = read_pointer_kind(r);
	/* The qualifiers of data that is itself a constant pointer are those of the pointer. */
	const char *cv = sort == 'Q' || sort == 'S' ? "" : cv_text(*r->at);
	if (*r->at)
		++r->at;
	if (r->flags & UNDECORATE_NAME_ONLY)
		return name;
	return JOIN(r, before, filled(r, text, spaced(r, spaced(r, cv, *kind ? kind + 1 : ""), name)));
}

/* A table of a class, with the bases it is for. */
static const char *read_table(reader *r, const char *name)
{
	const char *bases = "";
	read_pointer_kind(r);
	const char *cv = cv_text(*r->at);
	if (*r->at)
		++r->at;
	while (!r->failed && *r->at && !take(r, '@')) {
		const char *base = JOIN(r, "`", read_scoped(r, NULL), "'");
		bases = *bases ? JOIN(r, bases, "s ", base) : base;
	}
	if (r->flags & UNDECORATE_NAME_ONLY)
		return name;
	name = spaced(r, cv, name);
	return *bases ? JOIN(r, name, "{for ", bases, "}") : name;
}

static const char *read_member(reader *r, const char *name, int kind)
{
	const char code = *r->at++;
	const char *before = "", *after = "", *text, *adjustment = "";
	int member = 0;
	if (code == '$') {
		/* A thunk that corrects the object while its bases are constructed. */
		const char which = *r->at;
		if (which == 'B') {
			++r->at;
			const char *slot = read_number_text(r);
			if (!take(r, 'A'))
				return fail(r);
			const char *convention = read_convention(r);
			if (r->flags & UNDECORATE_NAME_ONLY)
				return JOIN(r, name, "{", slot, "}'");
			convention = r->flags & UNDECORATE_NO_LANGUAGE ? "" : convention;
			return JOIN(r, "[thunk]:", *convention ? " " : "", convention, *convention ? " " : "", name, "{", slot, ",{flat}}' }'");
		}
		if (which < '0' || which > '5')
			return fail(r);
		++r->at;
		adjustment = JOIN(r, "`vtordisp{", read_number_text(r));
		adjustment = JOIN(r, adjustment, ",", read_number_text(r), "}' ");
		before = JOIN(r, "[thunk]:", access_text(r, (which - '0') / 2), r->flags & UNDECORATE_NO_MEMBER ? "" : "virtual ");
		member = 1;
	} else if (code < 'A' || code > 'Z')
		return fail(r);
	else if (code < 'Y') {
		const int access = (code - 'A') / 8, sort = (code - 'A') % 8 / 2;
		member = sort != 1;
		before = JOIN(r, sort == 3 ? "[thunk]:" : "", access_text(r, access), r->flags & UNDECORATE_NO_MEMBER ? "" : sort == 1 ? "static " : sort >= 2 ? "virtual " : "");
		if (sort == 3)
			adjustment = JOIN(r, "`adjustor{", read_number_text(r), "}' ");
	}
	if (member) {
		const char *self = read_pointer_kind(r), *reference = take(r, 'G') ? "&" : take(r, 'H') ? "&&" : "";
		const char *cv = cv_text(*r->at);
		if (*r->at)
			++r->at;
		if ((r->flags & UNDECORATE_NO_THIS) != UNDECORATE_NO_THIS)
			after = JOIN(r, cv, *self ? self : *cv ? " " : "", reference, *reference ? " " : "");
	}
	if (!(r->flags & UNDECORATE_NAME_ONLY))
		name = JOIN(r, name, adjustment);
	if (kind == NAME_CONVERSION) {
		/* The type a conversion gives is what the function returns. */
		const char *const start = r->at;
		reader ahead = *r;
		read_convention(&ahead);
		const char *type = read_type(&ahead, "");
		r->room = ahead.room;
		r->failed |= ahead.failed;
		r->at = start;
		name = JOIN(r, name, type);
		text = read_function(r, name, after, 0, 0);
	} else
		text = read_function(r, name, after, 0, !(r->flags & UNDECORATE_NO_RETURNS));
	return r->flags & UNDECORATE_NAME_ONLY ? name : JOIN(r, before, text);
}

static const char *read_symbol(reader *r)
{
	const char *name, *scopes;
	int kind = NAME_PLAIN;
	if (!take(r, '?') || ++r->depth > 64)
		return fail(r);
	if (r->at[0] == '?' && r->at[1] == '$') {
		r->at += 2;
		name = read_template(r);
		keep_name(r, name);
	} else if (r->at[0] == '?') {
		++r->at;
		name = read_operator(r, &kind);
	} else if (*r->at >= '0' && *r->at <= '9')
		name = read_scope(r);
	else {
		name = read_identifier(r);
		keep_name(r, name);
	}
	if (r->failed)
		return "";
	--r->depth;
	if (kind == NAME_STRING) {
		while (*r->at)
			++r->at;
		return name;
	}
	if (kind == NAME_TYPE) {
		take(r, '@');
		take(r, '8');
		return name;
	}
	scopes = kind == NAME_WHOLE ? "" : read_scoped(r, NULL);
	if (kind == NAME_CONSTRUCTOR || kind == NAME_DESTRUCTOR)
		name = JOIN(r, scopes, kind == NAME_DESTRUCTOR ? "::~" : "::", innermost(r, scopes));
	else if (*scopes)
		name = JOIN(r, scopes, "::", name);
	const char code = *r->at;
	if (code >= '0' && code <= '4')
		return read_data(r, name);
	if (code == '5') {
		++r->at;
		return r->flags & UNDECORATE_NAME_ONLY ? name : JOIN(r, name, "{", read_number_text(r), "}'");
	}
	if (code == '6' || code == '7') {
		++r->at;
		return read_table(r, name);
	}
	if (code == '8' || code == '9') {
		++r->at;
		return name;
	}
	/* A name that says nothing of its type. */
	return code ? read_member(r, name, kind) : r->flags & UNDECORATE_NAME_ONLY ? name : JOIN(r, " ?? ", name);
}

size_t undecorate(const char *name, char *out, size_t size, unsigned flags, void *room)
{
	reader r = {.at = name, .room = room, .end = (char *)room + UNDECORATE_ROOM, .flags = flags};
	const char *text;
	size_t length = 0;
	if (!size)
		return 0;
	if (flags & UNDECORATE_NAME_ONLY)
		r.flags |= UNDECORATE_NO_KINDS;
	if (flags & UNDECORATE_TYPE_ONLY) {
		text = read_type(&r, "");
	} else if (*name == '?')
		text = read_symbol(&r);
	else
		return 0;
	if (r.failed || !*text)
		return 0;
	for (; text[length] && length + 1 < size; ++length)
		out[length] = text[length];
	out[length] = 0;
	return length;
}
