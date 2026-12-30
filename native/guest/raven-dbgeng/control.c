/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "dbgeng.h"

/* The control of a target: here only the wait that completes an attachment, its stack and what kind of machine it is for. */

/* A process attached without the debugging interface has one event, that it is there. */
static METHOD wait_event(face *this, ULONG flags, ULONG timeout)
{
	if (flags)
		return E_INVALIDARG;
	if (!looked_at.process)
		return E_UNEXPECTED;
	looked_at.ready = TRUE;
	return S_OK;
}

static METHOD execution_status(face *this, ULONG *status)
{
	if (!status)
		return E_INVALIDARG;
	*status = looked_at.ready ? DEBUG_STATUS_BREAK : DEBUG_STATUS_NO_DEBUGGEE;
	return S_OK;
}

static METHOD debuggee_type(face *this, ULONG *class, ULONG *qualifier)
{
	if (!class || !qualifier)
		return E_INVALIDARG;
	*class = looked_at.ready ? DEBUG_CLASS_USER_WINDOWS : DEBUG_CLASS_UNINITIALIZED;
	*qualifier = DEBUG_USER_WINDOWS_PROCESS;
	return S_OK;
}

static ULONG machine_of_target(void)
{
	BOOL wow = FALSE;
	SYSTEM_INFO system;
	GetNativeSystemInfo(&system);
	IsWow64Process(looked_at.process, &wow);
	return wow || system.wProcessorArchitecture != PROCESSOR_ARCHITECTURE_AMD64 ? IMAGE_FILE_MACHINE_I386 : IMAGE_FILE_MACHINE_AMD64;
}

static METHOD processor_type(face *this, ULONG *type)
{
	if (!looked_at.ready)
		return E_UNEXPECTED;
	return type ? *type = machine_of_target(), S_OK : E_INVALIDARG;
}

static METHOD wide_pointers(face *this)
{
	return !looked_at.ready ? E_UNEXPECTED : machine_of_target() == IMAGE_FILE_MACHINE_AMD64 ? S_OK : S_FALSE;
}

static METHOD page_size(face *this, ULONG *size)
{
	SYSTEM_INFO system;
	GetSystemInfo(&system);
	return size ? *size = system.dwPageSize, S_OK : E_INVALIDARG;
}
