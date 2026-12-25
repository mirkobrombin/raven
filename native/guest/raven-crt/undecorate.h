/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#pragma once

#include <stddef.h>

/* What to leave out of a readable name; the values are those of UnDecorateSymbolName and __unDName. */
enum {
	UNDECORATE_NO_UNDERSCORES = 0x1,
	UNDECORATE_NO_KEYWORDS = 0x2,
	UNDECORATE_NO_RETURNS = 0x4,
	UNDECORATE_NO_MODEL = 0x8,
	UNDECORATE_NO_LANGUAGE = 0x10,
	UNDECORATE_NO_THIS = 0x60,
	UNDECORATE_NO_ACCESS = 0x80,
	UNDECORATE_NO_THROW = 0x100,
	UNDECORATE_NO_MEMBER = 0x200,
	UNDECORATE_NO_RETURN_MODEL = 0x400,
	UNDECORATE_NAME_ONLY = 0x1000,
	UNDECORATE_TYPE_ONLY = 0x2000,
	UNDECORATE_NO_SPECIAL = 0x4000,
	UNDECORATE_NO_KINDS = 0x8000
};

#define UNDECORATE_ROOM 65536

/* Writes a name the Microsoft C++ compiler decorated as it reads in C++ and returns its length, or 0 when it is no such name. The work is
 * done in UNDECORATE_ROOM bytes the caller lends. */
size_t undecorate(const char *name, char *out, size_t size, unsigned flags, void *room);
