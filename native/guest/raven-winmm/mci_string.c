/* SPDX-License-Identifier: MIT
 *
 * The MCI's commands as strings: a command, a device and words that each stand for a flag, a number or a name. The words are turned
 * into the structures of the commands as numbers, and what those answer back into text.
 */
#include "mci.h"

#define MAX_WORDS 64

/* What the word of a command brings with it. */
enum kind {
	KIND_FLAG,
	/* A time or number that follows, which goes to the place named. */
	KIND_FROM,
	KIND_TO,
	KIND_TRACK,
	KIND_NUMBER,
	/* The item asked for, or the time format to set, is the value beside the word. */
	KIND_ITEM,
	KIND_FORMAT,
	KIND_AUDIO,
	/* A name that follows. */
	KIND_TYPE,
	KIND_ALIAS,
	/* A number that follows and that nothing here has a use for. */
	KIND_PASSED,
};

typedef struct keyword {
	UINT message;
	const WCHAR *text;
	DWORD flag;
	enum kind kind;
	/* The value of an item or a format, or where in MCI_WAVE_SET_PARMS a number goes. */
	DWORD value;
} keyword;

#define SET_AT(field) offsetof(MCI_WAVE_SET_PARMS, field)
