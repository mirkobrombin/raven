/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "undecorate.c"

/* The readable form of a name the C++ compiler decorated, in the caller's buffer or in one from the caller's own allocator. A name that is
 * not decorated comes back as it is. */
CRT char *__unDName(char *out, const char *name, int size, void *(__cdecl *allocate)(size_t), void(__cdecl *release)(void *), unsigned short flags)
{
	enum { LONGEST = 8192 };
	char *room = name ? HeapAlloc(GetProcessHeap(), 0, UNDECORATE_ROOM + LONGEST) : NULL;
	if (!room)
		return NULL;
	char *text = room + UNDECORATE_ROOM;
	size_t length = undecorate(name, text, LONGEST, flags, room);
	if (!length)
		for (; name[length] && length < LONGEST - 1; ++length)
			text[length] = name[length];
	if (!out)
		out = allocate ? allocate(length + 1) : NULL;
	else if (size <= 0)
		out = NULL;
	else if (length >= (size_t)size)
		length = (size_t)size - 1;
	if (out) {
		memcpy(out, text, length);
		out[length] = 0;
	}
	HeapFree(GetProcessHeap(), 0, room);
	return out;
}

CRT char *__unDNameEx(char *out, const char *name, int size, void *(__cdecl *allocate)(size_t), void(__cdecl *release)(void *), void *arguments, unsigned flags)
{
	return __unDName(out, name, size, allocate, release, (unsigned short)flags);
}
