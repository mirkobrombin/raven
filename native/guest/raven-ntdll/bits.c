/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: runs of bits in a bitmap, an array of 32-bit words with the lowest bit of the first one first. */
#include "ntdll_private.h"

typedef struct {
	ULONG SizeOfBitMap;
	ULONG *Buffer;
} RTL_BITMAP;

typedef struct {
	ULONG StartingIndex, NumberOfBits;
} RTL_BITMAP_RUN;

#define NONE 0xffffffffU

static BOOL bit(const RTL_BITMAP *map, ULONG at)
{
	return map->Buffer[at / 32] >> (at & 31) & 1;
}

/* The next run of bits of a value at or after `from`; its length, 0 without one. */
static ULONG next_run(const RTL_BITMAP *map, ULONG from, BOOL value, ULONG *start)
{
	while (from < map->SizeOfBitMap && bit(map, from) != value)
		++from;
	*start = from;
	while (from < map->SizeOfBitMap && bit(map, from) == value)
		++from;
	return from - *start;
}

/* The run of bits of a value that ends at or before `from`, looking back. */
static ULONG run_before(const RTL_BITMAP *map, ULONG from, BOOL value, ULONG *start)
{
	*start = from;
	if (!map->SizeOfBitMap)
		return 0;
	LONGLONG at = min(from, map->SizeOfBitMap - 1);
	while (at >= 0 && bit(map, (ULONG)at) != value)
		--at;
	if (at < 0)
		return 0;
	const LONGLONG end = at;
	while (at >= 0 && bit(map, (ULONG)at) == value)
		--at;
	*start = (ULONG)(at + 1);
	return (ULONG)(end - at);
}

static ULONG longest_run(const RTL_BITMAP *map, BOOL value, ULONG *start)
{
	ULONG best = 0, at = 0, first, length;
	while ((length = next_run(map, at, value, &first))) {
		if (length > best) {
			best = length;
			if (start)
				*start = first;
		}
		at = first + length;
	}
	return best;
}

/* The first runs of a bitmap, or its longest ones with the longest first. */
static ULONG list_runs(const RTL_BITMAP *map, BOOL value, RTL_BITMAP_RUN *runs, ULONG room, BOOLEAN longest)
{
	ULONG count = 0, at = 0, first, length;
	while ((length = next_run(map, at, value, &first))) {
		at = first + length;
		if (!longest) {
			if (count == room)
				break;
			runs[count++] = (RTL_BITMAP_RUN){first, length};
			continue;
		}
		ULONG place = count;
		while (place && runs[place - 1].NumberOfBits < length)
			--place;
		if (place == room)
			continue;
		if (count < room)
			++count;
		for (ULONG index = count - 1; index > place; --index)
			runs[index] = runs[index - 1];
		runs[place] = (RTL_BITMAP_RUN){first, length};
	}
	return count;
}

NATIVE(ULONG) RtlFindNextForwardRunClear(const RTL_BITMAP *map, ULONG from, ULONG *start)
{
	return next_run(map, from, FALSE, start);
}
