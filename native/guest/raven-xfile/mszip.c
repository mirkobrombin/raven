/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The deflate format of RFC 1951, in the blocks of compressed DirectX files. */
#include "xfile.h"

typedef struct {
	const BYTE *at, *end;
	uint32_t bits;
	UINT held;
	BOOL broken;
} bit_reader;

typedef struct {
	WORD counts[16], symbols[288];
} huffman;

static const WORD length_bases[] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const BYTE length_bits[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const WORD distance_bases[] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
	8193, 12289, 16385, 24577};
static const BYTE distance_bits[] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

static UINT take(bit_reader *in, UINT count)
{
	while (in->held < count) {
		if (in->at == in->end) {
			in->broken = TRUE;
			return 0;
		}
		in->bits |= (uint32_t)*in->at++ << in->held;
		in->held += 8;
	}
	const UINT value = in->bits & ((1u << count) - 1);
	in->bits >>= count;
	in->held -= count;
	return value;
}

static void build(huffman *code, const BYTE *lengths, UINT count)
{
	WORD offsets[16] = {0};
	memset(code, 0, sizeof *code);
	for (UINT symbol = 0; symbol < count; ++symbol)
		++code->counts[lengths[symbol]];
	code->counts[0] = 0;
	for (UINT length = 1; length < 16; ++length)
		offsets[length] = (WORD)(offsets[length - 1] + code->counts[length - 1]);
	for (UINT symbol = 0; symbol < count; ++symbol)
		if (lengths[symbol])
			code->symbols[offsets[lengths[symbol]]++] = (WORD)symbol;
}

static UINT decode(bit_reader *in, const huffman *code)
{
	int value = 0, first = 0, index = 0;
	for (UINT length = 1; length < 16; ++length) {
		value |= (int)take(in, 1);
		const int count = code->counts[length];
		if (value - count < first)
			return code->symbols[index + value - first];
		index += count;
		first = (first + count) << 1;
		value <<= 1;
	}
	in->broken = TRUE;
	return 0;
}

static void read_codes(bit_reader *in, huffman *literals, huffman *distances)
{
	static const BYTE order[] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
	const UINT literal_count = take(in, 5) + 257, distance_count = take(in, 5) + 1, code_count = take(in, 4) + 4;
	BYTE lengths[320] = {0};
	if (literal_count > 286 || distance_count > 30) {
		in->broken = TRUE;
		return;
	}
	for (UINT index = 0; index < code_count; ++index)
		lengths[order[index]] = (BYTE)take(in, 3);
	build(literals, lengths, 19);
	memset(lengths, 0, sizeof lengths);
	for (UINT index = 0; index < literal_count + distance_count && !in->broken;) {
		const UINT symbol = decode(in, literals);
		if (symbol < 16) {
			lengths[index++] = (BYTE)symbol;
			continue;
		}
		const BYTE value = symbol == 16 && index ? lengths[index - 1] : 0;
		UINT times = symbol == 16 ? 3 + take(in, 2) : symbol == 17 ? 3 + take(in, 3) : 11 + take(in, 7);
		if ((symbol == 16 && !index) || index + times > literal_count + distance_count) {
			in->broken = TRUE;
			return;
		}
		while (times--)
			lengths[index++] = value;
	}
	build(literals, lengths, literal_count);
	build(distances, lengths + literal_count, distance_count);
}

static void fixed_codes(huffman *literals, huffman *distances)
{
	BYTE lengths[288];
	for (UINT symbol = 0; symbol < 288; ++symbol)
		lengths[symbol] = symbol < 144 ? 8 : symbol < 256 ? 9 : symbol < 280 ? 7 : 8;
	build(literals, lengths, 288);
	memset(lengths, 5, 30);
	build(distances, lengths, 30);
}

/* `out` has all that came before `start`; the block has to fill it exactly to `end`. */
BOOL mszip_inflate(const BYTE *from, size_t size, BYTE *out, size_t start, size_t end)
{
	bit_reader in = {from + 2, from + size, 0, 0, FALSE};
	size_t at = start;
	BOOL last = FALSE;
	if (size < 2 || from[0] != 'C' || from[1] != 'K')
		return FALSE;
	while (!last && !in.broken) {
		huffman literals, distances;
		last = take(&in, 1) != 0;
		const UINT kind = take(&in, 2);
		if (!kind) {
			in.bits = in.held = 0;
			const UINT count = take(&in, 16), inverse = take(&in, 16);
			if (in.broken || (count ^ inverse) != 0xffff || count > (size_t)(in.end - in.at) || count > end - at)
				return FALSE;
			memcpy(out + at, in.at, count);
			in.at += count;
			at += count;
			continue;
		}
		if (kind == 3)
			return FALSE;
		if (kind == 2)
			read_codes(&in, &literals, &distances);
		else
			fixed_codes(&literals, &distances);
		while (!in.broken) {
			const UINT symbol = decode(&in, &literals);
			if (in.broken || symbol == 256)
				break;
			if (symbol < 256) {
				if (at == end)
					return FALSE;
				out[at++] = (BYTE)symbol;
				continue;
			}
			if (symbol > 285)
				return FALSE;
			UINT length = length_bases[symbol - 257] + take(&in, length_bits[symbol - 257]);
			const UINT code = decode(&in, &distances);
			if (in.broken || code > 29)
				return FALSE;
			const size_t distance = distance_bases[code] + take(&in, distance_bits[code]);
			if (distance > at || length > end - at)
				return FALSE;
			for (; length; --length, ++at)
				out[at] = out[at - distance];
		}
	}
	return !in.broken && at == end;
}

typedef struct {
	BYTE *at;
	uint32_t bits;
	UINT held;
} bit_writer;

static void put(bit_writer *out, UINT value, UINT count)
{
	out->bits |= value << out->held;
	for (out->held += count; out->held >= 8; out->held -= 8, out->bits >>= 8)
		*out->at++ = (BYTE)out->bits;
}

/* Codes go with their highest bit first. */
static void put_code(bit_writer *out, UINT code, UINT count)
{
	UINT turned = 0;
	for (UINT bit = 0; bit < count; ++bit)
		turned |= (code >> bit & 1) << (count - 1 - bit);
	put(out, turned, count);
}

static void put_literal(bit_writer *out, UINT symbol)
{
	if (symbol < 144)
		put_code(out, 0x30 + symbol, 8);
	else if (symbol < 256)
		put_code(out, 0x190 + symbol - 144, 9);
	else if (symbol < 280)
		put_code(out, symbol - 256, 7);
	else
		put_code(out, 0xc0 + symbol - 280, 8);
}

/* One block with the fixed codes. `out` has room for a stored block, which takes the place of one that would be longer. */
size_t mszip_deflate(const BYTE *all, size_t start, size_t end, BYTE *out)
{
	enum { HASHES = 4096 };
	const size_t count = end - start;
	BYTE *const made = HeapAlloc(GetProcessHeap(), 0, count * 2 + 16);
	size_t *const heads = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, HASHES * sizeof *heads);
	size_t size = count + 7;
	if (made && heads) {
		bit_writer writer = {made, 0, 0};
#define HASH(at) ((all[at] ^ all[(at) + 1] << 4 ^ all[(at) + 2] << 7) & (HASHES - 1))
		/* Places are kept plus one: zero is none. */
		for (size_t at = start > 32768 ? start - 32768 : 0; at + 2 < start; ++at)
			heads[HASH(at)] = at + 1;
		put(&writer, 3, 3);
		for (size_t at = start; at < end;) {
			UINT length = 0;
			size_t before = 0;
			if (end - at > 2) {
				before = heads[HASH(at)];
				heads[HASH(at)] = at + 1;
				if (before && at + 1 - before <= 32768)
					while (length < 258 && at + length < end && all[before - 1 + length] == all[at + length])
						++length;
			}
			if (length < 3) {
				put_literal(&writer, all[at++]);
				continue;
			}
			const size_t distance = at + 1 - before;
			UINT symbol = ARRAYSIZE(length_bases) - 1, code = ARRAYSIZE(distance_bases) - 1;
			while (length_bases[symbol] > length)
				--symbol;
			while (distance_bases[code] > distance)
				--code;
			put_literal(&writer, 257 + symbol);
			put(&writer, length - length_bases[symbol], length_bits[symbol]);
			put_code(&writer, code, 5);
			put(&writer, (UINT)distance - distance_bases[code], distance_bits[code]);
			for (++at; --length; ++at)
				if (end - at > 2)
					heads[HASH(at)] = at + 1;
		}
#undef HASH
		put_literal(&writer, 256);
		put(&writer, 0, 7);
		if ((size_t)(writer.at - made) + 2 < size) {
			size = (size_t)(writer.at - made) + 2;
			memcpy(out + 2, made, size - 2);
		}
	}
	out[0] = 'C';
	out[1] = 'K';
	if (size == count + 7) {
		const WORD counts[] = {(WORD)count, (WORD)~count};
		out[2] = 1;
		memcpy(out + 3, counts, sizeof counts);
		memcpy(out + 7, all + start, count);
	}
	HeapFree(GetProcessHeap(), 0, made);
	HeapFree(GetProcessHeap(), 0, heads);
	return size;
}
