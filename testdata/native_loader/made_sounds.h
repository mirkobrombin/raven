/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* A small project of XACT made here as its tool would: the settings, a bank of sounds and a bank of waves. */
#pragma once
#include "../../native/guest/raven-xaudio2/xact_types.h"

#define NOWHERE 0xffffffffu
/* The tables that find a name have this many places; those of names of a letter and a digit follow one another from here. */
enum { PLACES = 16, NAME_STEP = 7 };

typedef struct made {
	BYTE data[0x18000];
	UINT32 size;
} made;

static void put(made *to, UINT32 value, UINT32 bytes)
{
	for (; bytes; --bytes, value >>= 8)
		to->data[to->size++] = (BYTE)value;
}
static void put_float(made *to, float value)
{
	union { float number; UINT32 bits; } both = {value};
	put(to, both.bits, 4);
}
static void put_text(made *to, const char *text, UINT32 size)
{
	for (UINT32 at = 0; at < size; ++at)
		to->data[to->size++] = *text ? *text++ : 0;
}
static void set(made *to, UINT32 at, UINT32 value)
{
	for (int byte = 0; byte < 4; ++byte, value >>= 8)
		to->data[at + byte] = (BYTE)value;
}

/* The sum of all that follows its place. */
static void seal(made *to)
{
	UINT32 sum = 0xffff;
	for (UINT32 at = 18; at < to->size; ++at) {
		sum ^= to->data[at];
		for (int bit = 0; bit < 8; ++bit)
			sum = sum & 1 ? sum >> 1 ^ 0x8408 : sum >> 1;
	}
	sum ^= 0xffff;
	to->data[8] = (BYTE)sum;
	to->data[9] = (BYTE)(sum >> 8);
}

/* The places in the table of names, those that share one linked through the names; then each name with the next of its place. */
static void put_names(made *to, UINT32 places_at, UINT32 names_at, UINT32 text_at, const char *const *names, const BYTE *places, UINT32 count)
{
	WORD first[PLACES], next[32];
	memset(first, 0xff, sizeof first);
	memset(next, 0xff, sizeof next);
	for (UINT32 at = count; at-- > 0;) {
		next[at] = first[places[at]];
		first[places[at]] = (WORD)at;
	}
	set(to, places_at, to->size);
	for (UINT32 at = 0; at < PLACES; ++at)
		put(to, first[at], 2);
	set(to, names_at, to->size);
	UINT32 text = to->size + count * 6;
	set(to, text_at, text);
	for (UINT32 at = 0; at < count; ++at) {
		put(to, text, 4);
		put(to, next[at], 2);
		text += lstrlenA(names[at]) + 1;
	}
	for (UINT32 at = 0; at < count; ++at)
		put_text(to, names[at], lstrlenA(names[at]) + 1);
}

/* ---- the settings ---- */

enum { VAR_PUBLIC = 1, VAR_READ_ONLY = 2, VAR_OF_CUE = 4, VAR_RESERVED = 8 };
