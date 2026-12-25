/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "dbghelp.h"

/* Walking a stack from the innermost call out. A frame of 32-bit code holds the caller's frame and the return address; 64-bit code has
 * tables that say what each function put on the stack. The memory is read through the program's own function when it gives one, so the
 * stack may be that of another process. */

typedef struct walker {
	HANDLE process;
	PREAD_PROCESS_MEMORY_ROUTINE64 read;
	PFUNCTION_TABLE_ACCESS_ROUTINE64 table;
	PGET_MODULE_BASE_ROUTINE64 base;
} walker;

/* Tells the first call for a stack from the ones after it. */
enum { WALKED = 0x6b6c6177 };

/* An entry of the table of functions of 64-bit code, which 32-bit headers do not have. */
typedef struct function64 {
	DWORD begin, end, unwind;
} function64;

static BOOL own_process(HANDLE process) { return process == GetCurrentProcess() || GetProcessId(process) == GetCurrentProcessId(); }

static BOOL peek(const walker *by, DWORD64 address, void *out, DWORD size)
{
	SIZE_T copied = 0;
	DWORD done = 0;
	if (by->read)
		return by->read(by->process, address, out, size, &done) && done == size;
	return address == (ULONG_PTR)address && ReadProcessMemory(by->process, (const void *)(ULONG_PTR)address, out, size, &copied) && copied == size;
}

/* The entry is kept until the next call, as programs that copy it at once expect. */
API(PVOID) SymFunctionTableAccess64(HANDLE process, DWORD64 address)
{
	static function64 kept;
	void *result = NULL;
	lock_symbols();
	session *of = session_of(process);
	if (of && of->entries)
		result = of->entries(process, address, of->entries_context);
	else if (of && of->entries32)
		result = of->entries32(process, (DWORD)address, (PVOID)(ULONG_PTR)of->entries_context);
#ifdef _WIN64
	if (!result && own_process(process)) {
		DWORD64 base;
		result = RtlLookupFunctionEntry(address, &base, NULL);
	}
#endif
	module *in = of && !result ? module_at(of, address) : NULL;
	image from = {.process = process, .base = in ? in->base : 0};
	if (in && image_open(&from) && from.machine == IMAGE_FILE_MACHINE_AMD64) {
		const IMAGE_DATA_DIRECTORY *where = &from.directories[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
		const DWORD rva = (DWORD)(address - in->base);
		DWORD low = 0, high = where->Size / sizeof kept;
		while (low < high && !result) {
			const DWORD middle = low + (high - low) / 2;
			if (!image_read(&from, where->VirtualAddress + middle * (DWORD)sizeof kept, &kept, sizeof kept))
				break;
			if (rva < kept.begin)
				high = middle;
			else if (rva >= kept.end)
				low = middle + 1;
			else
				result = &kept;
		}
	}
	unlock_symbols();
	return result;
}

API(PVOID) SymFunctionTableAccess(HANDLE process, DWORD address) { return SymFunctionTableAccess64(process, address); }

API(PVOID) SymFunctionTableAccess64AccessRoutines(HANDLE process, DWORD64 address, PREAD_PROCESS_MEMORY_ROUTINE64 read, PGET_MODULE_BASE_ROUTINE64 base)
{
	return SymFunctionTableAccess64(process, address);
}

/* The registers of 64-bit code, by the numbers its unwind data gives them. */
typedef struct registers64 {
	DWORD64 integer[16], pc;
} registers64;

enum { STACK = 4, FRAME = 5 };
