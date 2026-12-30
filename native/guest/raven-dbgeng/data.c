/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "dbgeng.h"
#include <winternl.h>

/* The memory of the process looked at, and what the system calls it and its thread. */

static METHOD read_memory(face *this, ULONG64 address, void *into, ULONG size, ULONG *done)
{
	SIZE_T copied = 0;
	if (!looked_at.ready)
		return E_UNEXPECTED;
	if (!into)
		return E_INVALIDARG;
	const BOOL good = address == (ULONG_PTR)address && ReadProcessMemory(looked_at.process, (void *)(ULONG_PTR)address, into, size, &copied);
	if (done)
		*done = (ULONG)copied;
	return good || copied ? S_OK : HRESULT_FROM_WIN32(ERROR_READ_FAULT);
}

static METHOD write_memory(face *this, ULONG64 address, void *from, ULONG size, ULONG *done)
{
	SIZE_T copied = 0;
	if (!looked_at.ready)
		return E_UNEXPECTED;
	if (!from)
		return E_INVALIDARG;
	const BOOL good = address == (ULONG_PTR)address && WriteProcessMemory(looked_at.process, (void *)(ULONG_PTR)address, from, size, &copied);
	if (done)
		*done = (ULONG)copied;
	return good || copied ? S_OK : HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
}

const void *const data_methods[] = {
	FACE_METHODS,
	(const void *)read_memory, (const void *)write_memory, NONE(SearchVirtual, 9), (const void *)read_memory, (const void *)write_memory,
	NONE(ReadPointersVirtual, 5), NONE(WritePointersVirtual, 5), NONE(ReadPhysical, 6), NONE(WritePhysical, 6), NONE(ReadControl, 7),
	NONE(WriteControl, 7), NONE(ReadIo, 9), NONE(WriteIo, 9), NONE(ReadMsr, 3), NONE(WriteMsr, 4), NONE(ReadBusData, 8), NONE(WriteBusData, 8),
	NONE(CheckLowMemory, 1), NONE(ReadDebuggerData, 5), NONE(ReadProcessorSystemData, 6),
};

/* The engine numbers processes and threads from 0; there is one of each. */
static METHOD first_id(face *this, ULONG *id) { return !looked_at.ready ? E_UNEXPECTED : id ? *id = 0, S_OK : E_INVALIDARG; }
static METHOD one(face *this, ULONG *count) { return count ? *count = looked_at.ready, S_OK : E_INVALIDARG; }

static METHOD process_system_id(face *this, ULONG *id)
{
	return !looked_at.ready ? E_UNEXPECTED : id ? *id = looked_at.id, S_OK : E_INVALIDARG;
