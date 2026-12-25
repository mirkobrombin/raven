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
