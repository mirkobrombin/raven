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
