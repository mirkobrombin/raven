/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wldap32 component: the elements that programs build and read themselves. */
#include "directory.h"
#include <stdarg.h>

enum { DEEPEST = 32 };

typedef struct {
	BerElement public;
	/* What is written so far, with the places of what is not ended yet. */
	writer to;
	DWORD open[DEEPEST], depth;
	/* What is read, with the ends of what surrounds it. */
	BYTE *bytes;
	part from;
	const BYTE *ends[DEEPEST];
	DWORD read_depth;
} element;

static element *element_of(BerElement *public) { return CONTAINING_RECORD(public, element, public); }

BerElement *new_walk(const part *over)
{
	element *const made = make_room(sizeof *made);
	if (!made)
		return NULL;
	made->from = *over;
	return &made->public;
}

part *walk_of(BerElement *public) { return &element_of(public)->from; }

BerElement *__cdecl ber_init(BERVAL *value)
{
	element *made;
	if (!value || !(made = make_room(sizeof *made)))
		return NULL;
	if (!(made->bytes = copy_bytes(value->bv_val, value->bv_len))) {
		give_back(made);
		return NULL;
	}
	made->from.at = made->bytes;
	made->from.end = made->bytes + value->bv_len;
	return &made->public;
}

/* 1 stands for the distinguished encoding, the only one there is. */
BerElement *__cdecl ber_alloc_t(INT options)
{
	element *const made = options == 1 ? make_room(sizeof *made) : NULL;
	return made ? &made->public : NULL;
}

void __cdecl ber_free(BerElement *public, INT also_bytes)
{
	element *self;
	(void)also_bytes;
	if (!public)
		return;
	self = element_of(public);
	drop_writer(&self->to);
	give_back(self->bytes);
	give_back(self);
}

/* ---- values ---- */

void __cdecl ber_bvfree(BERVAL *value)
{
	if (value)
		give_back(value->bv_val);
	give_back(value);
}

void __cdecl ber_bvecfree(PBERVAL *values)
{
	PBERVAL *one;
	for (one = values; one && *one; ++one)
		ber_bvfree(*one);
	give_back(values);
}

BERVAL *__cdecl ber_bvdup(BERVAL *value)
{
	const part whole = {value ? (const BYTE *)value->bv_val : NULL, value ? (const BYTE *)value->bv_val + value->bv_len : NULL};
	return value ? value_of(&whole) : NULL;
}

INT __cdecl ber_flatten(BerElement *public, PBERVAL *out)
{
	element *const self = public ? element_of(public) : NULL;
	part whole;
	if (!self || !out || self->depth || self->to.failed)
		return -1;
	whole.at = self->to.bytes;
	whole.end = self->to.bytes + self->to.size;
	*out = value_of(&whole);
	return *out ? 0 : -1;
}

/* ---- writing ---- */

static BOOL open_element(element *self, BYTE tag)
{
	if (self->depth == DEEPEST)
		return FALSE;
	self->open[self->depth++] = begin(&self->to, tag);
	return TRUE;
}

static BOOL close_element(element *self)
{
	if (!self->depth)
		return FALSE;
	end(&self->to, self->open[--self->depth]);
	return TRUE;
}

/* The bits of a string, after the count of those at its end that do not count. */
static void put_bits(element *self, BYTE tag, const BYTE *bits, DWORD count)
{
	const DWORD size = (count + 7) / 8;
	BYTE *const made = make_room(size + 1);
	if (!made) {
		self->to.failed = TRUE;
		return;
	}
	made[0] = (BYTE)(size * 8 - count);
	memcpy(made + 1, bits, size);
	put_bytes(&self->to, tag, made, size + 1);
	give_back(made);
}
