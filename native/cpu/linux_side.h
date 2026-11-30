#pragma once

#include <stdint.h>

// What the guest with the host's C library (bootstrap_linux.c) hands the runtime: the addresses of its functions in the guest.
// bind_thread(selector) and unix_call(function, arguments) follow the Windows x64 convention, so Windows code calls them as it calls any
// function; open_library and find_symbol are Linux functions that unix_call runs.
#define RAVEN_LINUX_SIDE_VERSION 1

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
