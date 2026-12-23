/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "crypt_private.h"

#define DEEPEST 32

void *crypt_allocate(SIZE_T size)
{
	return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size);
}

void crypt_free(void *block)
{
	if (block)
		HeapFree(GetProcessHeap(), 0, block);
}

/* Takes the next element. The form without a length, which programs that write a message in pieces use, ends with two zero bytes that
 * belong to the element and not to its content. */
static BOOL next_element(struct span *from, struct element *out, int depth)
{
	const BYTE *start = from->data;
	DWORD left = from->size, length, count;
	struct span inside;
	struct element inner;

	if (left < 2 || depth > DEEPEST || (start[0] & 0x1f) == 0x1f)
		return FALSE;
	out->tag = start[0];
	length = start[1];
	start += 2;
	left -= 2;
	if (length == 0x80) {
		if (!(out->tag & 0x20))
			return FALSE;
		inside.data = start;
		inside.size = left;
		while (inside.size >= 2 && (inside.data[0] || inside.data[1]))
			if (!next_element(&inside, &inner, depth + 1))
				return FALSE;
		if (inside.size < 2)
			return FALSE;
		length = (DWORD)(inside.data - start);
		out->content.data = start;
		out->content.size = length;
		length += 2;
	} else {
		if (length & 0x80) {
			count = length & 0x7f;
			if (count > 4 || count > left)
				return FALSE;
			for (length = 0; count; --count, --left)
				length = length << 8 | *start++;
		}
		if (length > left)
			return FALSE;
		out->content.data = start;
		out->content.size = length;
	}
	out->whole.data = from->data;
	out->whole.size = (DWORD)(start - from->data) + length;
	from->data += out->whole.size;
	from->size -= out->whole.size;
	return TRUE;
}

BOOL der_next(struct span *from, struct element *out)
{
	return next_element(from, out, 0);
}

BOOL der_optional(struct span *from, BYTE tag, struct element *out)
{
	return from->size && from->data[0] == tag && der_next(from, out);
}

BOOL der_expect(struct span *from, BYTE tag, struct element *out)
{
	if (der_optional(from, tag, out))
		return TRUE;
	SetLastError(CRYPT_E_ASN1_BADTAG);
	return FALSE;
}

/* The bytes of an octet string, which may come in pieces that are octet strings themselves. */
BOOL der_octets(const struct element *octets, struct buffer *out)
{
	struct span inside = octets->content;
	struct element piece;

	if (!(octets->tag & 0x20)) {
		buffer_put(out, inside.data, inside.size);
		return !out->failed;
	}
	while (inside.size)
		if (!der_next(&inside, &piece) || (piece.tag & ~0x20) != DER_OCTETS || !der_octets(&piece, out))
			return FALSE;
	return !out->failed;
}

/* Writes a number with at least so many digits and a zero after it; returns where the zero is. */
char *put_decimal(char *to, DWORD value, DWORD digits)
{
	char text[10];
	DWORD count = 0;

	do
		text[count++] = (char)('0' + value % 10);
	while (value /= 10);
	for (; digits > count; --digits)
		*to++ = '0';
	while (count)
		*to++ = text[--count];
	*to = 0;
	return to;
}

BOOL der_oid_text(struct span oid, char *text, DWORD room)
{
	DWORD at, value = 0, used = 0;
	BOOL first = TRUE;
	char part[24];

	for (at = 0; at < oid.size; ++at) {
		if (value >> 25)
			return FALSE;
		value = value << 7 | (oid.data[at] & 0x7f);
		if (oid.data[at] & 0x80)
			continue;
		if (first) {
			const DWORD root = value < 80 ? value / 40 : 2;
			char *rest = put_decimal(part, root, 1);
			*rest = '.';
			put_decimal(rest + 1, value - root * 40, 1);
		} else {
			*part = '.';
			put_decimal(part + 1, value, 1);
		}
		if (used + lstrlenA(part) >= room)
			return FALSE;
		CopyMemory(text + used, part, lstrlenA(part) + 1);
		used += lstrlenA(part);
		first = FALSE;
		value = 0;
	}
	return !first && !(oid.data[oid.size - 1] & 0x80);
}

void buffer_free(struct buffer *buffer)
{
	crypt_free(buffer->data);
	ZeroMemory(buffer, sizeof *buffer);
}

static BOOL buffer_reserve(struct buffer *to, DWORD more)
{
	DWORD room;
	BYTE *data;

	if (to->failed)
		return FALSE;
	if (more <= to->room - to->size)
		return TRUE;
	room = to->room * 2 > to->size + more ? to->room * 2 : to->size + more + 64;
	data = room > to->size ? crypt_allocate(room) : NULL;
	if (data && to->size)
		CopyMemory(data, to->data, to->size);
	crypt_free(to->data);
	to->data = data;
	to->room = data ? room : 0;
	if (data)
		return TRUE;
	to->size = 0;
	to->failed = TRUE;
	SetLastError(ERROR_OUTOFMEMORY);
	return FALSE;
}

void buffer_put(struct buffer *to, const void *data, DWORD size)
{
	if (!size || !buffer_reserve(to, size))
		return;
	CopyMemory(to->data + to->size, data, size);
	to->size += size;
}

/* Starts an element whose length is known only once what it holds is written; der_close puts the length in. */
DWORD der_open(struct buffer *to, BYTE tag)
{
	buffer_put(to, &tag, 1);
	return to->size;
}

void der_close(struct buffer *to, DWORD start)
{
	BYTE length[5];
	DWORD size, count = 0, value;

	if (to->failed)
		return;
	size = to->size - start;
	if (size < 0x80) {
		length[count++] = (BYTE)size;
	} else {
		for (value = size; value; value >>= 8)
			++count;
		length[0] = (BYTE)(0x80 | count);
		for (value = count; value; --value)
			length[value] = (BYTE)(size >> 8 * (count - value));
		++count;
	}
	if (!buffer_reserve(to, count))
		return;
	MoveMemory(to->data + start + count, to->data + start, size);
	CopyMemory(to->data + start, length, count);
	to->size += count;
}

void der_put(struct buffer *to, BYTE tag, const void *data, DWORD size)
{
	const DWORD start = der_open(to, tag);
	buffer_put(to, data, size);
	der_close(to, start);
}

void der_put_number(struct buffer *to, DWORD value)
{
	BYTE bytes[5] = {0, (BYTE)(value >> 24), (BYTE)(value >> 16), (BYTE)(value >> 8), (BYTE)value};
	DWORD skip = 0;

	while (skip < 4 && !bytes[skip] && !(bytes[skip + 1] & 0x80))
		++skip;
	der_put(to, DER_INTEGER, bytes + skip, 5 - skip);
}

void der_put_oid(struct buffer *to, const char *text)
{
	const DWORD start = der_open(to, DER_OID);
	DWORD value = 0, index = 0, root = 0;
	BYTE bytes[5];
	int count;

	for (;; ++text) {
		if (*text >= '0' && *text <= '9') {
			value = value * 10 + (*text - '0');
			continue;
		}
		if (!index) {
			root = value * 40;
		} else {
			value += index == 1 ? root : 0;
			for (count = 0; !count || value; value >>= 7, ++count)
				bytes[4 - count] = (BYTE)((value & 0x7f) | (count ? 0x80 : 0));
			buffer_put(to, bytes + 5 - count, count);
		}
		++index;
		value = 0;
		if (*text != '.')
			break;
	}
	der_close(to, start);
}

/* An algorithm without parameters is written with a null in their place, as Windows writes it. */
void der_put_algorithm(struct buffer *to, const CRYPT_ALGORITHM_IDENTIFIER *algorithm)
{
	const DWORD start = der_open(to, DER_SEQUENCE);
	der_put_oid(to, algorithm->pszObjId);
	if (algorithm->Parameters.cbData)
		buffer_put(to, algorithm->Parameters.pbData, algorithm->Parameters.cbData);
	else
		der_put(to, DER_NULL, NULL, 0);
	der_close(to, start);
}

static int compare_elements(const struct element *one, const struct element *other)
{
	const DWORD size = min(one->whole.size, other->whole.size);
	DWORD at;

	for (at = 0; at < size; ++at)
		if (one->whole.data[at] != other->whole.data[at])
			return one->whole.data[at] < other->whole.data[at] ? -1 : 1;
	return one->whole.size < other->whole.size ? -1 : one->whole.size > other->whole.size;
}

/* Puts the elements written since start in the order of their bytes, which the encoding of a set asks for. */
void der_sort_set(struct buffer *to, DWORD start)
{
	struct span left = {to->data + start, to->size - start};
	struct element *elements, moving;
	struct buffer sorted = {0};
	DWORD count = 0, at, place;

	if (to->failed)
		return;
	while (left.size && der_next(&left, &moving))
		++count;
	if (count < 2 || !(elements = crypt_allocate(count * sizeof *elements)))
		return;
	left.data = to->data + start;
	left.size = to->size - start;
	for (at = 0; at < count && der_next(&left, &moving); ++at) {
		for (place = at; place && compare_elements(&moving, &elements[place - 1]) < 0; --place)
			elements[place] = elements[place - 1];
		elements[place] = moving;
	}
	for (at = 0; at < count; ++at)
		buffer_put(&sorted, elements[at].whole.data, elements[at].whole.size);
	if (!sorted.failed)
		CopyMemory(to->data + start, sorted.data, sorted.size);
	else
		to->failed = TRUE;
	buffer_free(&sorted);
	crypt_free(elements);
}
