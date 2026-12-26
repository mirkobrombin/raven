/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Small functions of many system libraries, each with what it takes, what it refuses and how. */
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <winternl.h>
#include <windns.h>
#include <lm.h>
#include <ole2.h>
#include <oledlg.h>
#include <icm.h>
#include <perflib.h>
#include <pdh.h>
#include <GL/gl.h>
#include <GL/glu.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "small_calls_answers.inc"
#endif

/* perflib.h keeps these from programs made for older systems. */
#ifndef PERF_COUNTERSET_MULTI_INSTANCES
#define PERF_COUNTERSET_SINGLE_INSTANCE 0
#define PERF_COUNTERSET_MULTI_INSTANCES 2
#endif
#ifndef PERF_ATTRIB_BY_REFERENCE
#define PERF_ATTRIB_BY_REFERENCE 1
#endif

/* LCS_sRGB and LCS_WINDOWS_COLOR_SPACE. */
#define COMMON_SPACE 0x73524742
#define SYSTEM_SPACE 0x57696e20

DEFINE_GUID(own_provider, 0x5d4a2e10, 0x7a11, 0x4c55, 0x9a, 0x01, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60);
DEFINE_GUID(first_set, 0x5d4a2e11, 0x7a11, 0x4c55, 0x9a, 0x01, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60);
DEFINE_GUID(second_set, 0x5d4a2e12, 0x7a11, 0x4c55, 0x9a, 0x01, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60);

static void *entry(const char *library, const char *name)
{
	void *found = (void *)GetProcAddress(LoadLibraryA(library), name);
	if (!found)
		note("no %s\n", name);
	return found;
}

/* ---- blocks of the network functions ---- */

static void show_blocks(void)
{
	void *block = NULL, *moved;
	DWORD size = 77;
	NET_API_STATUS status = NetApiBufferAllocate(10, &block);
	FillMemory(block, 10, 0x5a);
	note("allocate %lu\n", status);
	status = NetApiBufferSize(block, &size);
	note("size %lu %lu\n", status, size);
	moved = NULL;
	status = NetApiBufferReallocate(block, 100, &moved);
	note("larger %lu", status);
	note(" %d %d\n", moved != NULL, ((BYTE *)moved)[9]);
	status = NetApiBufferSize(moved, &size);
	note("size %lu %lu\n", status, size);
	block = moved;
	status = NetApiBufferReallocate(block, 0, &moved);
	note("to nothing %lu %d\n", status, moved != NULL);
	status = NetApiBufferReallocate(NULL, 16, &moved);
	note("from nothing %lu", status);
	note(" %d\n", moved != NULL);
	status = NetApiBufferFree(moved);
	note("free %lu\n", status);
	status = NetApiBufferSize(NULL, &size);
	note("size of nothing %lu\n", status);
	block = (void *)1;
	status = NetApiBufferAllocate(0, &block);
	note("allocate nothing %lu", status);
	note(" %d\n", block != NULL);
	status = NetApiBufferFree(NULL);
	note("free nothing %lu\n", status);
}

/* ---- records of the name service ---- */
