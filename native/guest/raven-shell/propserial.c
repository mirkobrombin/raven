/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: property values as the property sets of compound files hold them ([MS-OLEPS] 2.15, TypedPropertyValue): the kind,
 * then the value in little-endian order, padded to four bytes. Texts are in the code page of their set, which may be UTF-16. */
#include "shell.h"

#include <oleauto.h>

#define UTF16_PAGE 1200

/* The memory a caller gives for values. It is an object of C++, whose methods take it in a register where programs are 32 bits wide. */
#ifdef __i386__
#define METHOD __attribute__((thiscall))
#else
#define METHOD
#endif
typedef struct Allocator {
	struct {
		void *(METHOD *allocate)(struct Allocator *, ULONG);
		void (METHOD *release)(struct Allocator *, void *);
	} const *methods;
} Allocator;

static FARPROC automation(const char *name)
{
	const HMODULE library = LoadLibraryW(L"oleaut32.dll");
	return library ? GetProcAddress(library, name) : NULL;
}

/* The bytes of a value whose kind has no more than bytes; none of the others can stand in a property set. */
static ULONG plain_size(VARTYPE kind)
{
	switch (kind) {
	case VT_I1:
	case VT_UI1:
		return 1;
	case VT_I2:
	case VT_UI2:
	case VT_BOOL:
		return 2;
	case VT_I4:
	case VT_UI4:
	case VT_R4:
	case VT_INT:
	case VT_UINT:
	case VT_ERROR:
		return 4;
	case VT_I8:
	case VT_UI8:
	case VT_R8:
	case VT_CY:
	case VT_DATE:
	case VT_FILETIME:
		return 8;
	default:
		return 0;
	}
}

/* ---- reading ---- */

typedef struct {
	const BYTE *at;
	Allocator *memory;
	USHORT page;
	BOOL failed;
} Reader;

static ULONG read_number(Reader *reader)
{
	ULONG number;
	memcpy(&number, reader->at, sizeof number);
	reader->at += sizeof number;
	return number;
}

static void *take_memory(Reader *reader, SIZE_T size)
{
	void *memory = size > ULONG_MAX ? NULL : reader->memory->methods->allocate(reader->memory, size ? (ULONG)size : 1);
	if (memory)
		memset(memory, 0, size);
	else
		reader->failed = TRUE;
	return memory;
}

static void *read_bytes(Reader *reader, ULONG size)
{
	void *memory = take_memory(reader, size);
	if (memory)
		memcpy(memory, reader->at, size);
	reader->at += (size + 3) & ~3U;
	return memory;
}
