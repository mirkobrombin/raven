/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The tables of C++ exceptions that Visual C++ 2019 and later pack for 64-bit programs, and the handler that reads them,
 * __CxxFrameHandler4 of vcruntime140_1.dll. They say what the older ones say, with numbers of as many bytes as they need, the parts a
 * function has not left out, and an entry of its own for each catch block, which names where the function goes on by a number. Included by
 * ucrtbase.c, after ucrtbase_cxx.c, whose types and way into a catch block it shares. */

#ifdef __x86_64__

/* What the first byte of a function's description says. */
enum { PACKED_CATCH = 1, PACKED_SEPARATED = 2, PACKED_ORDERED = 4, PACKED_UNWIND = 8, PACKED_TRIES = 16, PACKED_SYNCHRONOUS = 32, PACKED_NO_EXCEPT = 64 };
/* What the first byte of a catch block's says: which parts follow, and how many places the function may go on at. */
enum { BLOCK_FLAGS = 1, BLOCK_TYPE = 2, BLOCK_OBJECT = 4, BLOCK_SEPARATED = 8, BLOCK_PLACES = 16, BLOCK_PLACES_MASK = 0x30 };
/* What an unwind action does: nothing, destroy the object at an offset of the frame or the one a pointer there names, or run a funclet. */
enum { ACTION_NONE, ACTION_OBJECT, ACTION_POINTER, ACTION_FUNCLET };

typedef struct {
	unsigned flags;
	const BYTE *unwind, *tries, *map;
	unsigned frame;
} packed_function;

/* A number: the lowest clear bit of the first byte tells how many bytes it takes, and the rest of them are the number. */
static unsigned packed_number(const BYTE **at)
{
	const BYTE *const from = *at;
	unsigned value = 0;
	int size = 1;
	while (size < 5 && from[0] >> (size - 1) & 1)
		++size;
	if (size == 5) {
		memcpy(&value, from + 1, 4);
		*at += 5;
		return value;
	}
	memcpy(&value, from, size);
	*at += size;
	return value >> size;
}

static int packed_place(const BYTE **at)
{
	int value;
	memcpy(&value, *at, sizeof value);
	*at += sizeof value;
	return value;
}

static packed_function packed_read(const BYTE *at, ULONG64 base, unsigned start)
{
	packed_function out = {*at++, NULL, NULL, NULL, 0};
	if (out.flags & PACKED_ORDERED)
		packed_number(&at);
	if (out.flags & PACKED_UNWIND)
		out.unwind = (const BYTE *)base + packed_place(&at);
	if (out.flags & PACKED_TRIES)
		out.tries = (const BYTE *)base + packed_place(&at);
	out.map = (const BYTE *)base + packed_place(&at);
	/* A function laid out in several pieces has a map of states for each. */
	if (out.flags & PACKED_SEPARATED) {
		const BYTE *pieces = out.map;
		out.map = NULL;
		for (unsigned left = packed_number(&pieces); left; --left) {
			const unsigned piece = packed_place(&pieces);
			const int map = packed_place(&pieces);
			if (piece == start)
				out.map = (const BYTE *)base + map;
		}
	}
	if (out.flags & PACKED_CATCH)
		out.frame = packed_number(&at);
	return out;
}

/* The state of the code at an offset from its start: that of the last entry at or before it, each of which counts from the one before. */
static int packed_state(const BYTE *map, ULONG64 offset)
{
	int state = -1;
	if (!map)
		return state;
	ULONG64 from = 0;
	for (unsigned left = packed_number(&map); left; --left) {
		from += packed_number(&map);
		if (from > offset)
			break;
		state = (int)packed_number(&map) - 1;
	}
	return state;
}

typedef struct { unsigned kind, back, object; int action; } packed_action;

static packed_action packed_read_action(const BYTE **at)
{
	const unsigned first = packed_number(at);
	packed_action out = {first & 3, first >> 2, 0, 0};
	if (out.kind != ACTION_NONE)
		out.action = packed_place(at);
	if (out.kind == ACTION_OBJECT || out.kind == ACTION_POINTER)
		out.object = packed_number(at);
	return out;
}

/* Runs the unwind actions from a state back to the one asked for. An entry names the one before it by how many bytes back it lies, so the
 * walk goes by places in the table; the outermost entries name a place before its start. */
static void packed_unwind(ULONG64 frame, ULONG64 base, const BYTE *table, int state, int target)
{
	if (!table || state <= target)
		return;
	const unsigned count = packed_number(&table);
	if (state < 0 || (unsigned)state >= count)
		return;
	const BYTE *at = table, *stop = table - 1;
	for (int index = 0; index < state; ++index) {
		if (index == target)
			stop = at;
		packed_read_action(&at);
	}
	while (at > stop) {
		const BYTE *const own = at;
		const packed_action entry = packed_read_action(&at);
		at = own - entry.back;
		if (entry.kind == ACTION_FUNCLET)
			((funclet)(base + entry.action))(0, frame);
		else if (entry.kind != ACTION_NONE) {
			const ULONG64 place = frame + entry.object;
			((void (*)(ULONG64, ULONG64))(base + entry.action))(entry.kind == ACTION_POINTER ? *(const ULONG64 *)place : place, frame);
		}
		if (!entry.back)
			break;
	}
}

typedef struct { int start, end, catch_level; const BYTE *catches; } packed_try;

static packed_try packed_read_try(const BYTE **at, ULONG64 base)
{
	packed_try out;
	out.start = packed_number(at);
	out.end = packed_number(at);
	out.catch_level = packed_number(at);
	out.catches = (const BYTE *)base + packed_place(at);
	return out;
}

/* A catch block as the older tables describe it, and the places the function may go on at. */
static cxx_catch packed_read_catch(const BYTE **at, ULONG64 base, unsigned start, ULONG64 go_on[2])
{
	const unsigned parts = *(*at)++;
	cxx_catch out = {0};
	if (parts & BLOCK_FLAGS)
		out.flags = packed_number(at);
	if (parts & BLOCK_TYPE)
		out.type = packed_place(at);
	if (parts & BLOCK_OBJECT)
		out.offset = packed_number(at);
	out.handler = packed_place(at);
	go_on[0] = go_on[1] = 0;
	const unsigned places = (parts & BLOCK_PLACES_MASK) / BLOCK_PLACES;
	for (unsigned index = 0; index < places; ++index) {
		const ULONG64 place = parts & BLOCK_SEPARATED ? (unsigned)packed_place(at) : start + packed_number(at);
		if (index < 2)
			go_on[index] = base + place;
	}
	return out;
}

/* Offers the exception to the catch blocks of one try block. */
static void packed_offer(const EXCEPTION_RECORD *record, DISPATCHER_CONTEXT *dispatch, ULONG64 frame, BOOL within, const packed_try *block, BOOL cxx)
{
	const ULONG64 base = dispatch->ImageBase;
	void *object = cxx ? (void *)record->ExceptionInformation[1] : NULL;
	const cxx_throw_info *info = cxx ? (const cxx_throw_info *)record->ExceptionInformation[2] : NULL;
	const ULONG64 thrown_base = cxx ? record->ExceptionInformation[3] : 0;
	const BYTE *at = block->catches;
	for (unsigned left = packed_number(&at); left; --left) {
		ULONG64 go_on[2];
		const cxx_catch choice = packed_read_catch(&at, base, dispatch->FunctionEntry->BeginAddress, go_on);
		const cxx_type *wanted = choice.type ? (const cxx_type *)(base + choice.type) : NULL;
		if (wanted && wanted->mangled[0]) {
			const cxx_catchable *type;
			if (!info || !info->catchable || !(type = caught_type(info, thrown_base, wanted, choice.flags)))
				continue;
			if (choice.offset)
				copy_object(object, frame, &choice, type, thrown_base);
		}
		enter_catch(record, dispatch, frame, within, base + choice.handler, block->start, go_on);
	}
}

EXCEPTION_DISPOSITION raven_cxx_frame_handler4(EXCEPTION_RECORD *record, ULONG64 frame, CONTEXT *context, DISPATCHER_CONTEXT *dispatch)
{
	const ULONG64 base = dispatch->ImageBase;
	const unsigned start = dispatch->FunctionEntry->BeginAddress;
	const packed_function function = packed_read((const BYTE *)base + *(const unsigned *)dispatch->HandlerData, base, start);
	int state = packed_state(function.map, dispatch->ControlPc - base - start);
	const BOOL running = (function.flags & PACKED_CATCH) != 0;
	/* A catch block keeps the frame of its function in its own. */
	if (running)
		frame = *(const ULONG64 *)(frame + function.frame);
	const BYTE *at = function.tries;
	const unsigned count = at ? packed_number(&at) : 0;
	/* What a catch block built are the states after those of its try block, up to the level of its catches; the innermost such block is it. */
	packed_try own = {.start = -2, .end = -2};
	const BYTE *entry = at;
	for (unsigned index = 0; running && index < count && own.end == -2; ++index) {
		const packed_try block = packed_read_try(&entry, base);
		if (state > block.end && state <= block.catch_level)
			own = block;
	}
	const cxx_active *const active = active_catch(frame, own.end);
	if (active)
		state = active->state;
	if (record->ExceptionFlags & UNWINDING) {
		int target = unwind_target(record);
		const BOOL leaves = running && target < 0;
		if (leaves)
			target = own.end == -2 ? state : own.end;
		packed_unwind(frame, base, function.unwind, state, target);
		if (leaves)
			abandon_catch(record, frame, own.start);
		return ExceptionContinueSearch;
	}
	/* The catch blocks of a function whose own catch block is running were offered to the exception from that block's frame. */
	if (active)
		return ExceptionContinueSearch;
	const BOOL cxx = record->ExceptionCode == CXX_EXCEPTION && record->NumberParameters >= 4 &&
		record->ExceptionInformation[0] >= CXX_MAGIC_FIRST && record->ExceptionInformation[0] <= CXX_MAGIC_LAST;
	if (!cxx && (function.flags & PACKED_SYNCHRONOUS))
		return ExceptionContinueSearch;
	if (cxx)
		name_rethrown(record);
	BOOL translated = cxx;
	for (unsigned index = 0; index < count; ++index) {
		const packed_try block = packed_read_try(&at, base);
		if (state < block.start || state > block.end)
			continue;
		translate_exception(record, context, &translated);
		packed_offer(record, dispatch, frame, running && block.start > own.end, &block, cxx);
	}
	/* Nothing leaves a function that says it throws nothing. */
	if (cxx && (function.flags & PACKED_NO_EXCEPT))
		terminate();
	return ExceptionContinueSearch;
}

__asm__(".section .drectve\n\t.ascii \" -export:__CxxFrameHandler4=raven_cxx_frame_handler4\"\n\t.text");

#endif
