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

/* The caller's registers, by the data that tells what the start of the function did, undone from the last to the first. */
static BOOL unwind(const walker *by, DWORD64 base, function64 function, registers64 *at)
{
	enum { PUSH, ALLOCATE_LARGE, ALLOCATE_SMALL, SET_FRAME, SAVE, SAVE_FAR, EPILOGUE, SPARE, SAVE_XMM, SAVE_XMM_FAR, MACHINE_FRAME };
	enum { CHAINED = 4 };
	for (int depth = 0; depth < 32; ++depth) {
		BYTE header[4];
		WORD codes[256];
		const DWORD64 start = base + function.begin;
		if (!peek(by, base + function.unwind, header, sizeof header) || !peek(by, base + function.unwind + 4, codes, header[2] * 2U))
			return FALSE;
		const DWORD64 offset = depth ? ~0ULL : at->pc - start;
		const int frame = header[3] & 15;
		DWORD64 fixed = at->integer[STACK];
		/* With a frame register, what is saved lies from where it was set, as the stack may have moved since. */
		if (frame && offset >= header[1])
			fixed = at->integer[frame] - (header[3] >> 4) * 16ULL;
		else if (frame)
			for (int i = 0; i < header[2]; ++i)
				if ((codes[i] >> 8 & 15) == SET_FRAME && offset >= (codes[i] & 0xff))
					fixed = at->integer[frame] - (header[3] >> 4) * 16ULL;
		for (int i = 0; i < header[2];) {
			const int operation = codes[i] >> 8 & 15, value = codes[i] >> 12, done = offset >= (codes[i] & 0xff);
			DWORD64 *stack = &at->integer[STACK];
			switch (operation) {
			case PUSH:
				if (done) {
					if (!peek(by, *stack, &at->integer[value], 8))
						return FALSE;
					*stack += 8;
				}
				++i;
				break;
			case ALLOCATE_LARGE:
				if (done)
					*stack += value ? codes[i + 1] | (DWORD64)codes[i + 2] << 16 : codes[i + 1] * 8ULL;
				i += value ? 3 : 2;
				break;
			case ALLOCATE_SMALL:
				if (done)
					*stack += value * 8ULL + 8;
				++i;
				break;
			case SET_FRAME:
				if (done)
					*stack = at->integer[frame] - (header[3] >> 4) * 16ULL;
				++i;
				break;
			case SAVE:
				if (done && !peek(by, fixed + codes[i + 1] * 8ULL, &at->integer[value], 8))
					return FALSE;
				i += 2;
				break;
			case SAVE_FAR:
				if (done && !peek(by, fixed + (codes[i + 1] | (DWORD64)codes[i + 2] << 16), &at->integer[value], 8))
					return FALSE;
				i += 3;
				break;
			case EPILOGUE: ++i; break;
			case SPARE: i += 2; break;
			case SAVE_XMM: i += 2; break;
			case SAVE_XMM_FAR: i += 3; break;
			case MACHINE_FRAME:
				if (done) {
					const DWORD64 place = *stack + value * 8ULL;
					return peek(by, place, &at->pc, 8) && peek(by, place + 24, stack, 8);
				}
				++i;
				break;
			default: return FALSE;
			}
		}
		if (!(header[0] >> 3 & CHAINED))
			break;
		if (!peek(by, base + function.unwind + 4 + ((header[2] + 1U) & ~1U) * 2, &function, sizeof function))
			return FALSE;
	}
	if (!peek(by, at->integer[STACK], &at->pc, 8))
		return FALSE;
	at->integer[STACK] += 8;
	return TRUE;
}

static BOOL caller64(const walker *by, registers64 *at)
{
	const DWORD64 stack = at->integer[STACK];
	/* A return address is after the call, which may be the last thing of its function. */
	function64 *entry = by->table ? by->table(by->process, at->pc) : SymFunctionTableAccess64(by->process, at->pc);
	if (entry) {
		const function64 function = *entry;
		DWORD64 base = by->base ? by->base(by->process, at->pc) : SymGetModuleBase64(by->process, at->pc);
#ifdef _WIN64
		if (own_process(by->process)) {
			DWORD64 own = 0;
			if (RtlLookupFunctionEntry(at->pc, &own, NULL))
				base = own;
		}
#endif
		if (!base || !unwind(by, base, function, at))
			return FALSE;
	} else {
		if (!peek(by, stack, &at->pc, 8))
			return FALSE;
		at->integer[STACK] += 8;
	}
	return at->pc && at->integer[STACK] > stack;
}

static void set_address(ADDRESS64 *address, DWORD64 offset)
{
	address->Offset = offset;
	address->Segment = 0;
	address->Mode = AddrModeFlat;
}

/* The registers in the context of 64-bit code, from the first integer register to the program counter. */
enum { CONTEXT64_INTEGERS = 0x78 };

static BOOL walk64(const walker *by, STACKFRAME64 *frame, BYTE *context)
{
	registers64 at;
	if (!context)
		return set_error(ERROR_INVALID_PARAMETER);
	memcpy(&at, context + CONTEXT64_INTEGERS, sizeof at);
	if (frame->Reserved[0] == WALKED) {
		if (!caller64(by, &at))
			return FALSE;
		memcpy(context + CONTEXT64_INTEGERS, &at, sizeof at);
	}
	registers64 caller = at;
	set_address(&frame->AddrPC, at.pc);
	set_address(&frame->AddrStack, at.integer[STACK]);
	set_address(&frame->AddrFrame, at.integer[FRAME]);
	set_address(&frame->AddrReturn, caller64(by, &caller) ? caller.pc : 0);
	/* The first four arguments have a place above the return address, which the function may have filled. */
	if (frame->AddrReturn.Offset)
		peek(by, caller.integer[STACK], frame->Params, sizeof frame->Params);
	frame->FuncTableEntry = NULL;
	frame->Far = FALSE;
	frame->Virtual = frame->Reserved[0] != WALKED;
	frame->Reserved[0] = WALKED;
	return at.pc != 0;
}

enum { CONTEXT32_FRAME = 0xb4, CONTEXT32_PC = 0xb8, CONTEXT32_STACK = 0xc4 };
