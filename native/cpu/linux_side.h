#pragma once

#include <stdint.h>

// What the guest with the host's C library (bootstrap_linux.c) hands the runtime: the addresses of its functions in the guest.
// bind_thread(selector) and unix_call(function, arguments) follow the Windows x64 convention, so Windows code calls them as it calls any
// function; open_library and find_symbol are Linux functions that unix_call runs.
#define RAVEN_LINUX_SIDE_VERSION 2

// Where a thread keeps its binding to the Linux side in its TEB: the start of GdiTebBatch, which no GDI of the runtime uses. The thread
// block of the C library it borrows, and its selector of Syscall User Dispatch.
#define RAVEN_TEB_LINUX_THREAD 0x2f0
#define RAVEN_TEB_LINUX_SELECTOR 0x2f8

struct raven_linux_side {
	uint64_t version;
	uint64_t bind_thread, unix_call, open_library, find_symbol;
};

struct raven_linux_open {
	const char *name;
};

struct raven_linux_symbol {
	void *library;
	const char *name;
};
