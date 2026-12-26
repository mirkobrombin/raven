// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// Where the buffer of a FILE is, which the file streams share with it.

#include <Windows.h>
#include <stdio.h>

#include "older_file.h"

extern "C" {

// Under a name of its own, as the headers would have the library export one the older library does not have.
errno_t __cdecl raven_stream_buffer(FILE *stream, char ***base, char ***pointer, int **count)
{
	const auto file = reinterpret_cast<OlderFile *>(stream);
	if (base)
		*base = &file->base;
	if (pointer)
		*pointer = &file->pointer;
	if (count)
		*count = &file->count;
	return 0;
}

// Code outside the library reaches it as a function of another library.
#ifdef _WIN64
#pragma comment(linker, "/alternatename:_get_stream_buffer_pointers=raven_stream_buffer")
extern const void *const __imp__get_stream_buffer_pointers = reinterpret_cast<const void *>(raven_stream_buffer);
#else
#pragma comment(linker, "/alternatename:__get_stream_buffer_pointers=_raven_stream_buffer")
extern const void *const _imp___get_stream_buffer_pointers = reinterpret_cast<const void *>(raven_stream_buffer);
#endif
}
