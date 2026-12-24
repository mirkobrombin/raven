/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven tapi32 component: the telephony of a computer without lines and phones. Programs start it, learn where the computer is and how
 * numbers are dialled there, and have the telephone program of the host call them. */
#ifndef RAVEN_TAPI32_TELEPHONY_H
#define RAVEN_TAPI32_TELEPHONY_H

#include <windows.h>
#include <tapi.h>

typedef struct {
	WCHAR region[3];
	DWORD id, code;
	const WCHAR *trunk, *international, *name;
} country;

/* Where the computer is: what the registry says, or else the country of the user's settings. */
typedef struct {
	const country *where;
	WCHAR name[64], area[16];
	DWORD id;
	BOOL pulse;
} location;

extern const country countries[];
extern const int country_count;
const country *find_country(DWORD id);
void read_location(location *out);

/* The variable part of a structure that a program gives room for: texts go behind what is there, as wide or as narrow as it wants them. */
typedef struct {
	BYTE *base;
	DWORD room, needed;
	BOOL wide;
} filler;

/* The room for `size` bytes, or NULL when there is none any more; their place is told in any case. */
void *take_room(filler *self, DWORD size, DWORD *offset);
void put_text(filler *self, const WCHAR *text, DWORD *size, DWORD *offset);

/* Whether the program has started telephony, for lines or for phones. */
BOOL knows_application(DWORD handle, BOOL phones);

#endif
