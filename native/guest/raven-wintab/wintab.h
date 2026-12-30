/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* wintab32.dll: the tablet interface that drawing programs older than WM_POINTER read pens through, over the runtime's own tablets
 * (raven_tablet.h). A program describes a context, the part of the tablet it wants and what each packet should hold, and takes packets
 * out of its queue. info.c answers what there is, context.c keeps the contexts, packets.c shapes the packets and manager.c refuses the
 * calls that reconfigure a driver. */
#ifndef RAVEN_WINTAB_H
#define RAVEN_WINTAB_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stddef.h>
#include "../../nt/raven_tablet.h"

/* The items of a packet, in the order it holds them. */
#define PK_CONTEXT 0x0001u
#define PK_STATUS 0x0002u
#define PK_TIME 0x0004u
#define PK_CHANGED 0x0008u
#define PK_SERIAL 0x0010u
#define PK_CURSOR 0x0020u
#define PK_BUTTONS 0x0040u
#define PK_X 0x0080u
#define PK_Y 0x0100u
#define PK_Z 0x0200u
#define PK_PRESSURE 0x0400u
#define PK_BARREL_PRESSURE 0x0800u
#define PK_ORIENTATION 0x1000u
#define PK_ROTATION 0x2000u
#define PK_ALL 0x3fffu
/* Those the pens have; a program may still ask for the others and reads zeros. */
#define PK_KNOWN (PK_ALL & ~(PK_Z | PK_BARREL_PRESSURE | PK_ROTATION))

#define CXO_SYSTEM 0x0001u
#define CXO_MESSAGES 0x0004u
#define CXO_CSRMESSAGES 0x0008u
#define CXS_DISABLED 0x0001u
#define CXS_OBSCURED 0x0002u
#define CXS_ONTOP 0x0004u
#define MESSAGE_BASE 0x7ff0u
#define CONTEXTS 64
#define CONTEXT_NAME 40
/* 1 in the fixed point numbers of Wintab. */
#define ONE 0x10000u

/* What follows the name in LOGCONTEXT, whose two forms differ only in the characters of the name. */
struct settings {
	UINT options, status, locks, message_base, device, rate, items, relative, moves;
	DWORD buttons_down, buttons_up;
	LONG in_origin[3], in_extent[3], out_origin[3], out_extent[3];
	DWORD sensitivity[3];
	BOOL system_relative;
	int system_origin[2], system_extent[2];
	DWORD system_sensitivity[2];
};
struct description {
	WCHAR name[CONTEXT_NAME];
	struct settings settings;
};
struct description_narrow {
	char name[CONTEXT_NAME];
	struct settings settings;
};
_Static_assert(sizeof(struct settings) == 132, "LOGCONTEXT has 33 numbers after its name");

struct context {
	/* The handle, 0 for a place that is free. */
	DWORD id;
	HWND window;
	BOOL on;
	int queue;
	/* The serial number of the last packet taken out of the queue, and that packet, which relative items count from. */
	DWORD taken;
	RavenTabletSample last;
	struct description about;
};

extern CRITICAL_SECTION contexts_lock;
extern struct context contexts[CONTEXTS];

UINT tablets(void);
void default_context(struct description *about, BOOL system, UINT device);
UINT open_contexts(BOOL system);
struct context *find_context(HANDLE handle);
UINT packet_size(UINT items);

#endif
