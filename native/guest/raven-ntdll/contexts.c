/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: processor contexts with room for the extended states, and the Win32 names of the same calls. What describes the parts of a
 * context stands right behind it: the whole, the legacy part and the extended states, each an offset from there and a length. The runtime
 * reads the extended states of a context it is given at the same places (context_extended_area in native/nt/unwind.cpp). */
#include "ntdll_private.h"

__declspec(dllimport) ULONG NTAPI RtlNtStatusToDosError(NTSTATUS status);
#include <string.h>

typedef struct {
	LONG offset;
	ULONG length;
} chunk;

typedef struct {
	chunk all, legacy, extended;
} parts;

/* The head of the extended states and the upper halves of the YMM registers, of which 32-bit code uses the first eight. */
typedef struct {
	ULONGLONG mask, compaction, unused[6];
	BYTE halves[256];
} states;

enum {
	X86 = 0x10000, X64 = 0x100000, ARM = 0x200000, ARM64 = 0x400000, MACHINES = X86 | X64 | ARM | ARM64,
	FLOATING = 8, EXTENDED = 0x40, DESCRIBED = 32, STATES_ALIGNMENT = 64, STATES_HEAD = 64, AVX = 2, AVX_BIT = 1 << AVX, LEGACY_BITS = 3
};

/* The contexts of each processor: `most` has every bit a request may have, `extended` the one that asks for the extended states. */
typedef struct {
	ULONG machine, most, extended;
	USHORT size, alignment, flags;
} layout;

static const layout layouts[] = {
	{X86, 0xd801007f, 0x40, 0x2cc, 4, 0}, {X64, 0xf810005f, 0x40, 0x4d0, 16, 0x30},
	{ARM, 0xf820000f, 0, 0x1a0, 8, 0}, {ARM64, 0xf84000ff, 0x20, 0x390, 16, 0},
};

/* A run of bytes that one bit of the flags covers. */
typedef struct {
	USHORT bit, first, last;
} run;

static const run x86_runs[] = {
	{1, 0xb4, 0xcc}, {2, 0x9c, 0xb4}, {4, 0x8c, 0x9c}, {8, 0x1c, 0x8c}, {0x10, 4, 0x1c}, {0x20, 0xcc, 0x1ec},
};
static const run x64_runs[] = {
	{1, 0x38, 0x3a}, {1, 0x42, 0x48}, {1, 0x98, 0xa0}, {1, 0xf8, 0x100}, {2, 0x78, 0x98}, {2, 0xa0, 0xf8}, {4, 0x3a, 0x42},
	{8, 0x34, 0x38}, {8, 0x100, 0x2a0}, {0x10, 0x48, 0x78}, {0x10, 0x4b0, 0x4d0},
};

static NTSTATUS layout_of(ULONG flags, const layout **found)
{
	for (UINT index = 0; index < ARRAYSIZE(layouts); ++index)
		if ((flags & MACHINES) == layouts[index].machine) {
			/* The states kept for the kernel alone. */
			if (layouts[index].machine == X64 && (flags & 0x80))
				return STATUS_NOT_SUPPORTED;
			*found = &layouts[index];
			return flags & ~layouts[index].most ? STATUS_INVALID_PARAMETER : STATUS_SUCCESS;
		}
	return STATUS_INVALID_PARAMETER;
}

static ULONGLONG enabled_states(void) { return GetEnabledXStateFeatures(); }

NATIVE(ULONGLONG) RtlGetEnabledExtendedFeatures(ULONGLONG wanted) { return enabled_states() & wanted; }

static ULONG states_length(ULONGLONG wanted) { return STATES_HEAD + (enabled_states() & wanted & AVX_BIT ? sizeof ((states *)0)->halves : 0); }

NATIVE(NTSTATUS) RtlGetExtendedContextLength2(ULONG flags, ULONG *length, ULONGLONG wanted)
{
	const layout *form;
	const NTSTATUS status = layout_of(flags, &form);
	if (status)
		return status;
	if (!(flags & form->extended)) {
		*length = form->size + DESCRIBED + form->alignment - 1;
		return STATUS_SUCCESS;
	}
	if (!(enabled_states() & ~(ULONGLONG)LEGACY_BITS))
		return STATUS_NOT_SUPPORTED;
	*length = form->size + DESCRIBED + STATES_ALIGNMENT - 1 + states_length(wanted);
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) RtlGetExtendedContextLength(ULONG flags, ULONG *length) { return RtlGetExtendedContextLength2(flags, length, ~(ULONGLONG)0); }

static ULONG_PTR up_to(ULONG_PTR address, ULONG alignment) { return (address + alignment - 1) & ~(ULONG_PTR)(alignment - 1); }

NATIVE(NTSTATUS) RtlInitializeExtendedContext2(void *room, ULONG flags, parts **described, ULONGLONG wanted)
{
	const layout *form;
	const NTSTATUS status = layout_of(flags, &form);
	if (status)
		return status;
	const BOOL extended = (flags & form->extended) != 0;
	if (extended && !(enabled_states() & ~(ULONGLONG)LEGACY_BITS))
		return STATUS_NOT_SUPPORTED;
	BYTE *const context = (BYTE *)up_to((ULONG_PTR)room, form->alignment);
	parts *const own = (parts *)(context + form->size);
	*(ULONG *)(context + form->flags) = flags;
	own->all.offset = own->legacy.offset = -form->size;
	/* Without its extended registers an x86 context ends before them. */
	own->legacy.length = form->machine == X86 && !(flags & 0x20) ? offsetof(WOW64_CONTEXT, ExtendedRegisters) : form->size;
	if (extended) {
		states *const kept = (states *)up_to((ULONG_PTR)own + DESCRIBED, STATES_ALIGNMENT);
		const ULONG length = states_length(wanted);
		memset(kept, 0, length);
		/* The highest bit says that the states stand close together, one after the other. */
		kept->compaction = 1ull << 63 | (enabled_states() & wanted & ~(ULONGLONG)LEGACY_BITS);
		own->extended.offset = (LONG)((BYTE *)kept - (BYTE *)own);
		own->extended.length = length;
		own->all.length = form->size + own->extended.offset + length;
	} else {
		own->extended.offset = DESCRIBED + 1;
		own->extended.length = 0;
		own->all.length = form->size + DESCRIBED;
	}
	*described = own;
	return STATUS_SUCCESS;
}

NATIVE(NTSTATUS) RtlInitializeExtendedContext(void *room, ULONG flags, parts **described)
{
	return RtlInitializeExtendedContext2(room, flags, described, ~(ULONGLONG)0);
}

static states *states_of(parts *own) { return (states *)((BYTE *)own + own->extended.offset); }

NATIVE(void *) RtlLocateLegacyContext(parts *own, ULONG *length)
{
	if (length)
		*length = own->legacy.length;
	return (BYTE *)own + own->legacy.offset;
}

NATIVE(void *) RtlLocateExtendedFeature(parts *own, ULONG feature, ULONG *length)
{
	if (feature != AVX || own->extended.length < sizeof(states))
		return NULL;
	if (length)
		*length = sizeof ((states *)0)->halves;
	return states_of(own)->halves;
}

NATIVE(ULONGLONG) RtlGetExtendedFeaturesMask(parts *own) { return states_of(own)->mask & ~(ULONGLONG)LEGACY_BITS; }

NATIVE(void) RtlSetExtendedFeaturesMask(parts *own, ULONGLONG mask) { states_of(own)->mask = enabled_states() & mask & ~(ULONGLONG)LEGACY_BITS; }

/* What describes the parts of a context by itself. */
static parts *parts_of(void *context, const layout *form) { return (parts *)((BYTE *)context + form->size); }

static void copy_legacy(BYTE *to, const BYTE *from, const layout *form, ULONG flags)
{
	const run *const runs = form->machine == X86 ? x86_runs : x64_runs;
	const UINT count = form->machine == X86 ? ARRAYSIZE(x86_runs) : ARRAYSIZE(x64_runs);
	for (UINT index = 0; index < count; ++index)
		if (flags & runs[index].bit)
			memcpy(to + runs[index].first, from + runs[index].first, runs[index].last - runs[index].first);
}

/* A state that the source holds goes over; the target keeps its own numbers of one that the source has in its first state. */
static NTSTATUS copy_states(parts *to, parts *from)
{
	if (to->extended.length < STATES_HEAD || from->extended.length < STATES_HEAD)
		return STATUS_BUFFER_OVERFLOW;
	states *const target = states_of(to), *const source = states_of(from);
	target->mask = source->mask & target->compaction & ~(1ull << 63);
	if (target->mask & AVX_BIT) {
		if (to->extended.length < sizeof(states) || from->extended.length < sizeof(states))
			return STATUS_BUFFER_OVERFLOW;
		memcpy(target->halves, source->halves, sizeof target->halves);
	}
	return STATUS_SUCCESS;
}

/* The contexts of the processors this system runs on. */
static NTSTATUS copied_layout(ULONG flags, const layout **form)
{
	const NTSTATUS status = layout_of(flags, form);
	return status ? status : (*form)->machine & (X86 | X64) ? STATUS_SUCCESS : STATUS_INVALID_PARAMETER;
}

NATIVE(NTSTATUS) RtlCopyExtendedContext(parts *to, ULONG flags, parts *from)
{
	const layout *form;
	const NTSTATUS status = copied_layout(flags, &form);
	if (status)
		return status;
	BYTE *const target = RtlLocateLegacyContext(to, NULL);
	copy_legacy(target, RtlLocateLegacyContext(from, NULL), form, flags);
	*(ULONG *)(target + form->flags) = flags;
	return flags & EXTENDED ? copy_states(to, from) : STATUS_SUCCESS;
}

/* What both the request names and the source has goes over, and the target says that it has it. The extended states need their room in both. */
NATIVE(NTSTATUS) RtlCopyContext(void *to, ULONG flags, void *from)
{
	const layout *form;
	const NTSTATUS status = copied_layout(flags, &form);
	if (status)
		return status;
	ULONG *const own = (ULONG *)((BYTE *)to + form->flags);
	const ULONG held = *(const ULONG *)((const BYTE *)from + form->flags);
	if (!(held & *own & form->machine))
		return STATUS_INVALID_PARAMETER;
	const ULONG copied = flags & held;
	if ((copied & EXTENDED) && !(*own & EXTENDED))
		return STATUS_BUFFER_OVERFLOW;
	copy_legacy(to, from, form, copied);
	*own |= copied;
	return copied & EXTENDED ? copy_states(parts_of(to, form), parts_of(from, form)) : STATUS_SUCCESS;
}

/* The Win32 calls know the extended states only of the processor the program runs on. */
#ifdef _WIN64
static const layout *const native_layout = &layouts[1];
enum { NATIVE_FLOATING = 8, SAVED = 0x100, VECTORS = 256 };
#else
static const layout *const native_layout = &layouts[0];
enum { NATIVE_FLOATING = 0x20, SAVED = 0xcc, VECTORS = 128 };
#endif
enum { SAVED_HEAD = 160 };

static ULONG *native_flags(void *context)
{
	ULONG *const flags = (ULONG *)((BYTE *)context + native_layout->flags);
	return *flags & native_layout->machine ? flags : NULL;
}

static BOOL refuse(DWORD error)
{
	SetLastError(error);
	return FALSE;
}

NATIVE(BOOL) InitializeContext2(void *room, DWORD flags, PCONTEXT *context, DWORD *length, ULONG64 wanted)
{
	ULONG needed;
	NTSTATUS status = RtlGetExtendedContextLength2(flags, &needed, wanted);
	if (status)
		return refuse(RtlNtStatusToDosError(status));
	const BOOL fits = room && *length >= needed;
	*length = needed;
	if (!fits)
		return refuse(ERROR_INSUFFICIENT_BUFFER);
	parts *own;
	status = RtlInitializeExtendedContext2(room, flags, &own, wanted);
	if (status)
		return refuse(RtlNtStatusToDosError(status));
	*context = RtlLocateLegacyContext(own, NULL);
	return TRUE;
}

NATIVE(BOOL) InitializeContext(void *room, DWORD flags, PCONTEXT *context, DWORD *length)
{
	return InitializeContext2(room, flags, context, length, ~(ULONG64)0);
}

NATIVE(BOOL) GetXStateFeaturesMask(PCONTEXT context, DWORD64 *mask)
{
	const ULONG *const flags = native_flags(context);
	*mask = 0;
	if (flags && (*flags & NATIVE_FLOATING))
		*mask |= LEGACY_BITS;
	if (flags && (*flags & EXTENDED))
		*mask |= RtlGetExtendedFeaturesMask(parts_of(context, native_layout));
	return TRUE;
}

NATIVE(BOOL) SetXStateFeaturesMask(PCONTEXT context, DWORD64 mask)
{
	ULONG *const flags = native_flags(context);
	if (flags && (mask & LEGACY_BITS))
		*flags |= NATIVE_FLOATING;
	if (flags && (*flags & EXTENDED))
		RtlSetExtendedFeaturesMask(parts_of(context, native_layout), mask);
	else if (mask & ~(DWORD64)LEGACY_BITS)
		return refuse(ERROR_INVALID_PARAMETER);
	return TRUE;
}

NATIVE(PVOID) LocateXStateFeature(PCONTEXT context, DWORD feature, DWORD *length)
{
	const ULONG *const flags = native_flags(context);
	if (!flags)
		return NULL;
	if (feature > 1)
		return *flags & EXTENDED ? RtlLocateExtendedFeature(parts_of(context, native_layout), feature, length) : NULL;
	if (length)
		*length = feature ? VECTORS : SAVED_HEAD;
	return (BYTE *)context + SAVED + (feature ? SAVED_HEAD : 0);
}

NATIVE(BOOL) CopyContext(PCONTEXT to, DWORD flags, PCONTEXT from)
{
	const NTSTATUS status = RtlCopyContext(to, flags, from);
	return status ? refuse(RtlNtStatusToDosError(status)) : TRUE;
}
