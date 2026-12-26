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

NATIVE(ULONG) RtlFindNextForwardRunSet(const RTL_BITMAP *map, ULONG from, ULONG *start)
{
	return next_run(map, from, TRUE, start);
}

NATIVE(ULONG) RtlFindLastBackwardRunClear(const RTL_BITMAP *map, ULONG from, ULONG *start)
{
	return run_before(map, from, FALSE, start);
}

NATIVE(ULONG) RtlFindLastBackwardRunSet(const RTL_BITMAP *map, ULONG from, ULONG *start)
{
	return run_before(map, from, TRUE, start);
}

NATIVE(ULONG) RtlFindLongestRunClear(const RTL_BITMAP *map, ULONG *start)
{
	return longest_run(map, FALSE, start);
}

NATIVE(ULONG) RtlFindLongestRunSet(const RTL_BITMAP *map, ULONG *start)
{
	return longest_run(map, TRUE, start);
}

NATIVE(ULONG) RtlFindClearRuns(const RTL_BITMAP *map, RTL_BITMAP_RUN *runs, ULONG room, BOOLEAN longest)
{
	return list_runs(map, FALSE, runs, room, longest);
}

NATIVE(ULONG) RtlFindSetRuns(const RTL_BITMAP *map, RTL_BITMAP_RUN *runs, ULONG room, BOOLEAN longest)
{
	return list_runs(map, TRUE, runs, room, longest);
}

/* The start of `count` set bits in a row, looked for from the hint on and then from the beginning. */
NATIVE(ULONG) RtlFindSetBits(const RTL_BITMAP *map, ULONG count, ULONG hint)
{
	if (hint >= map->SizeOfBitMap)
		hint = 0;
	if (!count)
		return hint & ~7U;
	for (int pass = 0; pass < (hint ? 2 : 1); ++pass) {
		ULONG at = pass ? 0 : hint, start, length;
		while ((length = next_run(map, at, TRUE, &start))) {
			if (length >= count)
				return start;
			at = start + length;
		}
	}
	return NONE;
}

NATIVE(ULONG) RtlFindSetBitsAndClear(RTL_BITMAP *map, ULONG count, ULONG hint)
{
	const ULONG start = RtlFindSetBits(map, count, hint);
	for (ULONG index = 0; start != NONE && index < count; ++index)
		map->Buffer[(start + index) / 32] &= ~(1U << ((start + index) & 31));
	return start;
}

NATIVE(ULONG) RtlNumberOfClearBits(const RTL_BITMAP *map)
{
	ULONG count = 0;
	for (ULONG index = 0; index < map->SizeOfBitMap; ++index)
		count += !bit(map, index);
	return count;
}

NATIVE(char) RtlFindLeastSignificantBit(ULONGLONG value)
{
	return (char)(value ? __builtin_ctzll(value) : -1);
}

NATIVE(char) RtlFindMostSignificantBit(ULONGLONG value)
{
	return (char)(value ? 63 - __builtin_clzll(value) : -1);
}

NATIVE(ULONG) RtlNumberOfSetBitsUlongPtr(ULONG_PTR value) { return (ULONG)__builtin_popcountll(value); }

/* How many bits of a value a part of the map has; all ones when the part is empty or passes the map's end. */
static ULONG count_in_range(const RTL_BITMAP *map, ULONG from, ULONG length, BOOL value)
{
	ULONG count = 0;
	if (!length || from >= map->SizeOfBitMap || length > map->SizeOfBitMap - from)
		return NONE;
	for (ULONG index = 0; index < length; ++index)
		count += bit(map, from + index) == value;
	return count;
}

NATIVE(ULONG) RtlNumberOfSetBitsInRange(const RTL_BITMAP *map, ULONG from, ULONG length) { return count_in_range(map, from, length, TRUE); }
NATIVE(ULONG) RtlNumberOfClearBitsInRange(const RTL_BITMAP *map, ULONG from, ULONG length) { return count_in_range(map, from, length, FALSE); }

static void put_bit(RTL_BITMAP *map, ULONG at, BOOL value)
{
	const ULONG mask = 1U << (at & 31);
	map->Buffer[at / 32] = value ? map->Buffer[at / 32] | mask : map->Buffer[at / 32] & ~mask;
}

/* The bits of a map from a place in another on, as many as both have. */
NATIVE(void) RtlCopyBitMap(const RTL_BITMAP *source, RTL_BITMAP *target, ULONG to)
{
	for (ULONG index = 0; index < source->SizeOfBitMap && to < target->SizeOfBitMap; ++index, ++to)
		put_bit(target, to, bit(source, index));
}

/* The bits of a map from a place in it, at the start of another. */
NATIVE(void) RtlExtractBitMap(const RTL_BITMAP *source, RTL_BITMAP *target, ULONG from, ULONG count)
{
	for (ULONG index = 0; index < count && index < target->SizeOfBitMap && from < source->SizeOfBitMap; ++index, ++from)
		put_bit(target, index, bit(source, from));
}

NATIVE(void) RtlClearBit(RTL_BITMAP *map, ULONG at) { put_bit(map, at, FALSE); }
