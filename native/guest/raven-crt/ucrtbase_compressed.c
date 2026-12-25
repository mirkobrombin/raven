/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The tables of C++ exceptions that Visual C++ 2019 and later pack for 64-bit programs, and the handler that reads them,
 * __CxxFrameHandler4 of vcruntime140_1.dll. They say what the older ones say, with numbers of as many bytes as they need, the parts a
 * function has not left out, and an entry of its own for each catch block, which names where the function goes on by a number. Included by
 * ucrtbase.c, after ucrtbase_cxx.c, whose types and way into a catch block it shares. */

#ifdef __x86_64__

/* What the first byte of a function's description says. */
enum { PACKED_CATCH = 1, PACKED_SEPARATED = 2, PACKED_ORDERED = 4, PACKED_UNWIND = 8, PACKED_TRIES = 16, PACKED_SYNCHRONOUS = 32, PACKED_NO_EXCEPT = 64 };
/* What the first byte of a catch block's says: which parts follow, and how many places the function may go on at. */
enum { BLOCK_FLAGS = 1, BLOCK_TYPE = 2, BLOCK_OBJECT = 4, BLOCK_SEPARATED = 8, BLOCK_PLACES = 16, BLOCK_PLACES_MASK = 0x30 };
/* What an unwind action does: nothing, destroy the object at an offset of the frame or the one a pointer there names, or run a funclet. */
enum { ACTION_NONE, ACTION_OBJECT, ACTION_POINTER, ACTION_FUNCLET };

typedef struct {
	unsigned flags;
	const BYTE *unwind, *tries, *map;
	unsigned frame;
} packed_function;

/* A number: the lowest clear bit of the first byte tells how many bytes it takes, and the rest of them are the number. */
static unsigned packed_number(const BYTE **at)
{
	const BYTE *const from = *at;
	unsigned value = 0;
	int size = 1;
	while (size < 5 && from[0] >> (size - 1) & 1)
		++size;
	if (size == 5) {
		memcpy(&value, from + 1, 4);
		*at += 5;
		return value;
	}
	memcpy(&value, from, size);
	*at += size;
	return value >> size;
}

static int packed_place(const BYTE **at)
{
	int value;
	memcpy(&value, *at, sizeof value);
	*at += sizeof value;
	return value;
}

static packed_function packed_read(const BYTE *at, ULONG64 base, unsigned start)
{
	packed_function out = {*at++, NULL, NULL, NULL, 0};
	if (out.flags & PACKED_ORDERED)
		packed_number(&at);
	if (out.flags & PACKED_UNWIND)
		out.unwind = (const BYTE *)base + packed_place(&at);
	if (out.flags & PACKED_TRIES)
		out.tries = (const BYTE *)base + packed_place(&at);
	out.map = (const BYTE *)base + packed_place(&at);
	/* A function laid out in several pieces has a map of states for each. */
	if (out.flags & PACKED_SEPARATED) {
		const BYTE *pieces = out.map;
		out.map = NULL;
		for (unsigned left = packed_number(&pieces); left; --left) {
			const unsigned piece = packed_place(&pieces);
			const int map = packed_place(&pieces);
			if (piece == start)
				out.map = (const BYTE *)base + map;
		}
	}
	if (out.flags & PACKED_CATCH)
		out.frame = packed_number(&at);
	return out;
}

/* The state of the code at an offset from its start: that of the last entry at or before it, each of which counts from the one before. */
static int packed_state(const BYTE *map, ULONG64 offset)
{
	int state = -1;
	if (!map)
		return state;
	ULONG64 from = 0;
	for (unsigned left = packed_number(&map); left; --left) {
		from += packed_number(&map);
		if (from > offset)
			break;
		state = (int)packed_number(&map) - 1;
	}
	return state;
}

typedef struct { unsigned kind, back, object; int action; } packed_action;
