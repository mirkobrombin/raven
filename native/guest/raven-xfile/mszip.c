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
