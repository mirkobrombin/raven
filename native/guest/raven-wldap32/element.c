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

INT __cdecl ber_printf(BerElement *public, PSTR format, ...)
{
	element *const self = public ? element_of(public) : NULL;
	BYTE tag = 0;
	BOOL good = self && format;
	va_list values;
	va_start(values, format);
	for (; good && *format; ++format) {
		const BYTE given = tag;
		tag = 0;
		switch (*format) {
		case 't': tag = (BYTE)va_arg(values, ULONG); break;
		case 'b': put_flag(&self->to, given ? given : BOOLEAN_TAG, va_arg(values, INT)); break;
		case 'e': put_number(&self->to, given ? given : ENUM_TAG, va_arg(values, INT)); break;
		case 'i': put_number(&self->to, given ? given : INTEGER_TAG, va_arg(values, INT)); break;
		case 'n': put_bytes(&self->to, given ? given : NULL_TAG, NULL, 0); break;
		case 's': put_text(&self->to, given ? given : OCTETS_TAG, va_arg(values, const char *)); break;
		case 'o': {
			const char *const bytes = va_arg(values, const char *);
			put_bytes(&self->to, given ? given : OCTETS_TAG, bytes, va_arg(values, ULONG));
			break;
		}
		case 'O': {
			const struct berval *const value = va_arg(values, const struct berval *);
			put_bytes(&self->to, given ? given : OCTETS_TAG, value ? value->bv_val : NULL, value ? value->bv_len : 0);
			break;
		}
		case 'X': {
			const BYTE *const bits = va_arg(values, const BYTE *);
			put_bits(self, given ? given : 3, bits, va_arg(values, ULONG));
			break;
		}
		case 'v': {
			char **texts;
			for (texts = va_arg(values, char **); texts && *texts; ++texts)
				put_text(&self->to, given ? given : OCTETS_TAG, *texts);
			break;
		}
		case 'V': {
			struct berval **bytes;
			for (bytes = va_arg(values, struct berval **); bytes && *bytes; ++bytes)
				put_bytes(&self->to, given ? given : OCTETS_TAG, (*bytes)->bv_val, (*bytes)->bv_len);
			break;
		}
		case '{': good = open_element(self, given ? given : SEQUENCE_TAG); break;
		case '[': good = open_element(self, given ? given : SET_TAG); break;
		case '}':
		case ']': good = close_element(self); break;
		default: good = FALSE;
		}
	}
	va_end(values);
	return good && !self->to.failed ? 0 : -1;
}

/* ---- reading ---- */

ULONG __cdecl ber_peek_tag(BerElement *public, ULONG *size)
{
	part rest, found;
	BYTE tag;
	if (!public || !size)
		return LBER_ERROR;
	rest = element_of(public)->from;
	if (!next_part(&rest, &tag, &found))
		return LBER_ERROR;
	*size = (ULONG)(found.end - found.at);
	return tag;
}

ULONG __cdecl ber_skip_tag(BerElement *public, ULONG *size)
{
	part rest, found;
	BYTE tag;
	if (!public || !size)
		return LBER_ERROR;
	rest = element_of(public)->from;
	if (!next_part(&rest, &tag, &found))
		return LBER_ERROR;
	*size = (ULONG)(found.end - found.at);
	element_of(public)->from.at = found.at;
	return tag;
}

/* The end of the sequence travels as the mark that the next call gets back. */
ULONG __cdecl ber_first_element(BerElement *public, ULONG *size, CHAR **mark)
{
	const ULONG tag = mark ? ber_skip_tag(public, size) : LBER_ERROR;
	if (tag == LBER_ERROR)
		return tag;
	*mark = (CHAR *)element_of(public)->from.at + *size;
	return *size ? ber_peek_tag(public, size) : LBER_DEFAULT;
}

ULONG __cdecl ber_next_element(BerElement *public, ULONG *size, CHAR *mark)
{
	return !public || (const CHAR *)element_of(public)->from.at >= mark ? LBER_DEFAULT : ber_peek_tag(public, size);
}

static BOOL enter(element *self)
{
	part found;
	BYTE tag;
	if (self->read_depth == DEEPEST || !next_part(&self->from, &tag, &found))
		return FALSE;
	self->ends[self->read_depth++] = self->from.end;
	self->from = found;
	return TRUE;
}

/* Out of what surrounds the place, whose rest is passed over. */
static BOOL leave(element *self)
{
	if (!self->read_depth)
		return FALSE;
	self->from.at = self->from.end;
	self->from.end = self->ends[--self->read_depth];
	return TRUE;
}

/* The rest of what surrounds the place as a list of texts or of values. */
static BOOL read_list(element *self, void ***out, BOOL values)
{
	part count = self->from, found;
	DWORD size = 0;
	BYTE tag;
	void **made;
	while (next_part(&count, &tag, &found))
		++size;
	if (!(made = make_room((size + 1) * sizeof *made)))
		return FALSE;
	for (size = 0; next_part(&self->from, &tag, &found); ++size)
		if (!(made[size] = values ? (void *)value_of(&found) : text_of(&found)))
			break;
	*out = made;
	return TRUE;
}

ULONG __cdecl ber_scanf(BerElement *public, PSTR format, ...)
{
	element *const self = public ? element_of(public) : NULL;
	BOOL good = self && format;
	part found;
	BYTE tag;
	va_list values;
	va_start(values, format);
	for (; good && *format; ++format)
		switch (*format) {
		case 'a': {
			char **const out = va_arg(values, char **);
			good = next_part(&self->from, &tag, &found) && (*out = text_of(&found));
			break;
		}
		case 'O': {
			struct berval **const out = va_arg(values, struct berval **);
			good = next_part(&self->from, &tag, &found) && (*out = value_of(&found));
			break;
		}
		case 'b':
		case 'e':
		case 'i': {
			INT *const out = va_arg(values, INT *);
			if ((good = next_part(&self->from, &tag, &found) && found.end > found.at && found.end - found.at <= 4))
				*out = number_of(&found);
			break;
		}
		case 'B': {
			char **const out = va_arg(values, char **);
			ULONG *const bits = va_arg(values, ULONG *);
			if ((good = next_part(&self->from, &tag, &found) && found.end > found.at)) {
				const BYTE unused = *found.at++;
				*bits = (ULONG)(found.end - found.at) * 8 - unused;
				good = (*out = text_of(&found)) != NULL;
			}
			break;
		}
		case 't': {
			ULONG *const out = va_arg(values, ULONG *);
			ULONG size;
			good = (*out = ber_peek_tag(public, &size)) != LBER_ERROR;
			break;
		}
		case 'n': good = next_part(&self->from, &tag, &found) && found.at == found.end; break;
		case 'x': good = next_part(&self->from, &tag, &found); break;
		case 'v': good = read_list(self, va_arg(values, void ***), FALSE); break;
		case 'V': good = read_list(self, va_arg(values, void ***), TRUE); break;
		case '{':
		case '[': good = enter(self); break;
		case '}':
		case ']': good = leave(self); break;
		default: good = FALSE;
		}
	va_end(values);
	return good ? 0 : LBER_ERROR;
}
