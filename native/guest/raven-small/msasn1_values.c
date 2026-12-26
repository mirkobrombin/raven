/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Values on their own: their order, their size and their memory. */
#include "msasn1.h"

static int by_length(ASN1uint32_t first, ASN1uint32_t second)
{
	return (int)(first - second);
}

/* How two texts of so many characters differ: in the first character that isn't the same, or in their length. */
#define FIRST_DIFFERENCE(first, second, type) \
	for (ASN1uint32_t index = 0; index < min((first)->length, (second)->length); ++index) \
		if ((first)->value[index] != (second)->value[index]) \
			return (int)((type)(first)->value[index] - (type)(second)->value[index]); \
	return by_length((first)->length, (second)->length)

int ASN1 ASN1charstring_cmp(ASN1charstring_t *first, ASN1charstring_t *second)
{
	FIRST_DIFFERENCE(first, second, signed char);
}

int ASN1 ASN1char16string_cmp(ASN1char16string_t *first, ASN1char16string_t *second)
{
	FIRST_DIFFERENCE(first, second, int);
}

int ASN1 ASN1char32string_cmp(ASN1char32string_t *first, ASN1char32string_t *second)
{
	FIRST_DIFFERENCE(first, second, ASN1uint32_t);
}

int ASN1 ASN1octetstring_cmp(ASN1octetstring_t *first, ASN1octetstring_t *second)
{
	for (ASN1uint32_t index = 0; index < min(first->length, second->length); ++index)
		if (first->value[index] != second->value[index])
			return first->value[index] < second->value[index] ? -1 : 1;
	return by_length(first->length, second->length);
}

int ASN1 ASN1open_cmp(ASN1open_t *first, ASN1open_t *second)
{
	ASN1octetstring_t one = {first->length, first->encoded}, other = {second->length, second->encoded};
	return ASN1octetstring_cmp(&one, &other);
}

int ASN1 ASN1ztcharstring_cmp(ASN1ztcharstring_t first, ASN1ztcharstring_t second)
{
	for (; *first && *first == *second; ++first)
		++second;
	const ASN1octet_t one = (ASN1octet_t)*first, other = (ASN1octet_t)*second;
	return one < other ? -1 : one > other;
}

/* The only order that is the one of the user's language. */
int ASN1 ASN1ztchar16string_cmp(ASN1ztchar16string_t first, ASN1ztchar16string_t second)
{
	return lstrcmpW(first, second);
}

int WINAPI ASN1ztchar32string_cmp(ASN1ztchar32string_t first, ASN1ztchar32string_t second);
int ASN1 ASN1ztchar32string_cmp(ASN1ztchar32string_t first, ASN1ztchar32string_t second)
{
	for (; *first && *first == *second; ++first)
		++second;
	return (int)(*first - *second);
}

/* Without the zeros that say nothing at the end, though never shorter than the other. */
static ASN1uint32_t bits_that_count(const ASN1bitstring_t *value, const ASN1bitstring_t *other)
{
	ASN1uint32_t bits = value->length;
	while (bits > other->length && !(value->value[(bits - 1) / 8] >> (7 - (bits - 1) % 8) & 1))
		--bits;
	return bits;
}

int ASN1 ASN1bitstring_cmp(ASN1bitstring_t *first, ASN1bitstring_t *second, int named)
{
	const ASN1uint32_t one = named ? bits_that_count(first, second) : first->length, other = named ? bits_that_count(second, first) : second->length, least = min(one, other);
	for (ASN1uint32_t index = 0; index < (least + 7) / 8; ++index) {
		const ASN1uint32_t extra = index == least / 8 ? 8 - least % 8 : 0;
		const int difference = (first->value[index] >> extra << extra) - (second->value[index] >> extra << extra);
		if (difference)
			return difference;
	}
	return by_length(one, other);
}

int ASN1 ASN1objectidentifier2_cmp(ASN1objectidentifier2_t *first, ASN1objectidentifier2_t *second)
{
	for (ASN1uint32_t index = 0; index < min(first->count, second->count); ++index)
		if (first->value[index] != second->value[index])
			return (int)(first->value[index] - second->value[index]);
	return first->count - second->count;
}

int ASN1 ASN1objectidentifier_cmp(ASN1objectidentifier_t *first, ASN1objectidentifier_t *second)
{
	ASN1objectidentifier_t one = *first, other = *second;
	int left = 0;
	for (; one && other; one = one->next, other = other->next)
		if (one->value != other->value)
			return (int)(one->value - other->value);
	for (; one; one = one->next)
		++left;
	for (; other; other = other->next)
		--left;
	return left;
}

/* Times of two zones are only known not to be the same. */
#define TIMES(first, second, ...) \
	if ((first)->universal != (second)->universal || (first)->diff != (second)->diff) \
		return 1; \
	const int differences[] = {__VA_ARGS__}; \
	for (int index = 0; index < ARRAYSIZE(differences); ++index) \
		if (differences[index]) \
			return differences[index]; \
	return 0
#define FIELD(name) first->name - second->name

int ASN1 ASN1generalizedtime_cmp(ASN1generalizedtime_t *first, ASN1generalizedtime_t *second)
{
	TIMES(first, second, FIELD(year), FIELD(month), FIELD(day), FIELD(hour), FIELD(minute), FIELD(second), FIELD(millisecond));
}

int ASN1 ASN1utctime_cmp(ASN1utctime_t *first, ASN1utctime_t *second)
{
	TIMES(first, second, FIELD(year), FIELD(month), FIELD(day), FIELD(hour), FIELD(minute), FIELD(second));
}

/* Numbers of any size, in two's complement with the highest byte first. */
static ASN1octet_t byte_of(const ASN1intx_t *value, ASN1uint32_t size, ASN1uint32_t index)
{
	return index >= size - value->length ? value->value[index - (size - value->length)] : value->length && value->value[0] & 0x80 ? 0xff : 0;
}

ASN1int32_t ASN1 ASN1intx_cmp(ASN1intx_t *first, ASN1intx_t *second)
{
	const ASN1uint32_t size = max(first->length, second->length);
	for (ASN1uint32_t index = 0; index < size; ++index) {
		/* The first byte holds the sign. */
		const ASN1octet_t flip = index ? 0 : 0x80;
		const int difference = (byte_of(first, size, index) ^ flip) - (byte_of(second, size, index) ^ flip);
		if (difference)
			return difference;
	}
	return 0;
}

ASN1uint32_t ASN1 ASN1intx2uint32(ASN1intx_t *value)
{
	ASN1uint32_t number = 0;
	for (ASN1uint32_t index = 0; index < value->length; ++index)
		number = number << 8 | value->value[index];
	return number;
}

ASN1int32_t ASN1 ASN1intx2int32(ASN1intx_t *value)
{
	const ASN1uint32_t number = ASN1intx2uint32(value);
	if (!value->length || value->length >= 4 || !(value->value[0] & 0x80))
		return (ASN1int32_t)number;
	return (ASN1int32_t)(number | MAXDWORD << value->length * 8);
}

ASN1uint32_t ASN1 ASN1intx_uoctets(ASN1intx_t *value)
{
	ASN1uint32_t zeros = 0;
	while (zeros < value->length && !value->value[zeros])
		++zeros;
	return value->length - zeros;
}

int ASN1 ASN1intxisuint32(ASN1intx_t *value)
{
	return !(value->length && value->value[0] & 0x80) && ASN1intx_uoctets(value) <= 4;
}

ASN1uint32_t ASN1 ASN1uint32_uoctets(ASN1uint32_t value)
{
	return value > 0xffffff ? 4 : value > 0xffff ? 3 : value > 0xff ? 2 : 1;
}

void ASN1 ASN1intx_setuint32(ASN1intx_t *made, ASN1uint32_t value)
{
	const ASN1octet_t bytes[] = {0, (ASN1octet_t)(value >> 24), (ASN1octet_t)(value >> 16), (ASN1octet_t)(value >> 8), (ASN1octet_t)value};
	ASN1uint32_t skipped = 0;
	while (skipped < 4 && !bytes[skipped] && !(bytes[skipped + 1] & 0x80))
		++skipped;
	made->length = 0;
	if (!(made->value = take_memory(sizeof bytes - skipped)))
		return;
	made->length = sizeof bytes - skipped;
	CopyMemory(made->value, bytes + skipped, made->length);
}

/* These two names are there and give nothing. */
void ASN1 ASN1intx_add(ASN1intx_t *made, ASN1intx_t *first, ASN1intx_t *second)
{
	(void)made;
	(void)first;
	(void)second;
}

void ASN1 ASN1intx_sub(ASN1intx_t *made, ASN1intx_t *first, ASN1intx_t *second)
{
	(void)made;
	(void)first;
	(void)second;
}

/* The fields stay as they are; only what they point to goes. */
#define RELEASE(name, type, member) \
	void ASN1 name(type *value) \
	{ \
		if (value) \
			drop_memory(value->member); \
	}
RELEASE(ASN1intx_free, ASN1intx_t, value)
RELEASE(ASN1octetstring_free, ASN1octetstring_t, value)
RELEASE(ASN1bitstring_free, ASN1bitstring_t, value)
RELEASE(ASN1charstring_free, ASN1charstring_t, value)
RELEASE(ASN1char16string_free, ASN1char16string_t, value)
RELEASE(ASN1char32string_free, ASN1char32string_t, value)
RELEASE(ASN1utf8string_free, ASN1wstring_t, value)
RELEASE(ASN1open_free, ASN1open_t, encoded)

void ASN1 ASN1objectidentifier_free(ASN1objectidentifier_t *value)
{
	if (value)
		drop_memory(*value);
}

void ASN1 ASN1ztcharstring_free(ASN1ztcharstring_t value)
{
	drop_memory(value);
}

void ASN1 ASN1ztchar16string_free(ASN1ztchar16string_t value)
{
	drop_memory(value);
}

void ASN1 ASN1ztchar32string_free(ASN1ztchar32string_t value)
{
	drop_memory(value);
}
