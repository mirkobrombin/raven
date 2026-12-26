/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The drivers of the audio compression manager and what is open of them. */
#pragma once
#include "driver.h"
#include <stddef.h>

#define EXPORT __declspec(dllexport)
#define ALLOC(size) HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size)
#define FREE(block) HeapFree(GetProcessHeap(), 0, block)

/* The first field of whatever a program has a handle of. */
enum { KIND_DRIVER_ID = 0x44415652, KIND_DRIVER = 0x4e415652, KIND_STREAM = 0x53415652 };

typedef LRESULT(CALLBACK *driver_function)(DWORD_PTR, HDRVR, UINT, LPARAM, LPARAM);

typedef struct driver_id {
	DWORD kind;
	struct driver_id *next;
	/* The library of an installed driver, or the function of one that is not in a library of its own. */
	WCHAR library[MAX_PATH];
	driver_function function;
	HMODULE module;
	/* What the driver answered when it was opened for the manager itself, which asks it about its formats this way. */
	DWORD_PTR own;
	BOOL loaded, failed, local, disabled;
	DWORD support, tags, filters;
	/* Whom to tell instead of a driver that has a window for its function. */
	HWND window;
	UINT message;
	struct open_driver *opened;
} driver_id;

typedef struct open_driver {
	DWORD kind;
	struct open_driver *next;
	driver_id *id;
	DWORD_PTR instance;
	struct stream *streams;
} open_driver;

/* A conversion that is open, with what its driver is told of it. */
typedef struct stream {
	DWORD kind;
	struct stream *next;
	open_driver *driver;
	/* Whether the driver was opened only for this. */
	BOOL owns_driver;
	DWORD prepared;
	acm_stream_instance about;
} stream;

extern CRITICAL_SECTION manager_lock;

/* The drivers in the order they are asked, with the installed ones listed when the first caller needs them. */
driver_id *first_driver(void);
driver_id *next_driver(const driver_id *before);
driver_id *id_of(HACMDRIVERID handle);
open_driver *driver_of(HACMDRIVER handle);
/* The driver of a handle of an open one, or of its number, which some functions take as well; NULL for another. */
driver_id *id_of_either(HACMDRIVER handle);
BOOL driver_ready(driver_id *id);
LRESULT ask_driver(driver_id *id, UINT message, const void *first, LPARAM second);
MMRESULT open_instance(driver_id *id, open_driver **out);
void close_instance(open_driver *driver);
/* Whether a driver knows a format's tag. */
BOOL knows_tag(driver_id *id, DWORD tag);

LRESULT CALLBACK pcm_driver(DWORD_PTR instance, HDRVR driver, UINT message, LPARAM first, LPARAM second);
