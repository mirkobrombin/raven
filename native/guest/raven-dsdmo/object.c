/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven sound effects component: dsdmo.dll, the media objects of DirectSound's effects.
 *
 * One object serves all of them: a table gives each its class, the interface of its parameters and what those are, and effects.c what it
 * does to the sounds. */
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <mmreg.h>
#include <ocidl.h>
#include <mediaobj.h>
#include <mediaerr.h>
#include <uuids.h>
#include <dsound.h>
#include <string.h>
#include "effects.h"

/* The interfaces of medparam.h, whose methods the header of the compiler has in another order. */
DEFINE_GUID(parameters_face, 0x6d6cbb61, 0xa223, 0x44aa, 0x84, 0x2f, 0xa2, 0xf0, 0x67, 0x50, 0xbe, 0x6e);
DEFINE_GUID(parameter_info_face, 0x6d6cbb60, 0xa223, 0x44aa, 0x84, 0x2f, 0xa2, 0xf0, 0x67, 0x50, 0xbe, 0x6d);
DEFINE_GUID(reference_time, 0x93ad712b, 0xdaa0, 0x4ffe, 0xbc, 0x81, 0xb0, 0xce, 0x50, 0x0f, 0xcd, 0xd9);

enum parameter_type { WHOLE, REAL, SWITCH, CHOICE };

typedef struct {
	int type;
	DWORD caps;
	float least, most, usual;
	WCHAR unit[32], label[32];
} parameter_info;

typedef struct {
	enum parameter_type type;
	/* Where the structure of the effect keeps it. */
	BYTE place;
	float least, most, usual;
	const WCHAR *unit, *label;
} parameter;

typedef struct {
	const GUID *class_id, *face;
	DWORD count;
	parameter parameters[EFFECT_VALUES];
} description;
