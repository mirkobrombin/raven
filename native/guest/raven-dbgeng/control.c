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

static METHOD processors(face *this, ULONG *count)
{
	SYSTEM_INFO system;
	GetSystemInfo(&system);
	return count ? *count = system.dwNumberOfProcessors, S_OK : E_INVALIDARG;
}

/* The calls the current thread is in. That is the calling one when the process looks at itself, the only case there is so far. */
static METHOD stack_trace(face *this, ULONG64 frame, ULONG64 stack, ULONG64 instruction, DEBUG_STACK_FRAME *frames, ULONG room, ULONG *filled)
{
	CONTEXT context;
	STACKFRAME64 at = {0};
	ULONG count = 0;
	if (!looked_at.ready)
		return E_UNEXPECTED;
	if (!frames)
		return E_INVALIDARG;
	if (looked_at.id != GetCurrentProcessId())
		return E_NOTIMPL;
	RtlCaptureContext(&context);
#ifdef _WIN64
	const DWORD machine = IMAGE_FILE_MACHINE_AMD64;
	context.Rip = instruction ? instruction : context.Rip;
	context.Rsp = stack ? stack : context.Rsp;
	context.Rbp = frame ? frame : context.Rbp;
	at.AddrPC.Offset = context.Rip, at.AddrStack.Offset = context.Rsp, at.AddrFrame.Offset = context.Rbp;
#else
	const DWORD machine = IMAGE_FILE_MACHINE_I386;
	context.Eip = instruction ? (DWORD)instruction : context.Eip;
	context.Esp = stack ? (DWORD)stack : context.Esp;
	context.Ebp = frame ? (DWORD)frame : context.Ebp;
	at.AddrPC.Offset = context.Eip, at.AddrStack.Offset = context.Esp, at.AddrFrame.Offset = context.Ebp;
#endif
	at.AddrPC.Mode = at.AddrStack.Mode = at.AddrFrame.Mode = AddrModeFlat;
	while (count < room && StackWalk64(machine, looked_at.process, GetCurrentThread(), &at, &context, NULL, SymFunctionTableAccess64,
			SymGetModuleBase64, NULL) && at.AddrPC.Offset) {
		DEBUG_STACK_FRAME *const out = &frames[count];
		ZeroMemory(out, sizeof *out);
		out->InstructionOffset = at.AddrPC.Offset;
		out->ReturnOffset = at.AddrReturn.Offset;
		out->FrameOffset = at.AddrFrame.Offset;
		out->StackOffset = at.AddrStack.Offset;
		out->FuncTableEntry = (ULONG_PTR)at.FuncTableEntry;
		CopyMemory(out->Params, at.Params, sizeof out->Params);
		out->Virtual = at.Virtual;
		out->FrameNumber = count++;
	}
	if (filled)
		*filled = count;
	return S_OK;
}

const void *const control_methods[] = {
	FACE_METHODS,
	NONE(GetInterrupt, 1), NONE(SetInterrupt, 2), NONE(GetInterruptTimeout, 2), NONE(SetInterruptTimeout, 2), NONE(GetLogFile, 5), NONE(OpenLogFile, 3),
	NONE(CloseLogFile, 1), NONE(GetLogMask, 2), NONE(SetLogMask, 2), NONE(Input, 4), NONE(ReturnInput, 2), NONE(Output, 0), NONE(OutputVaList, 4),
	NONE(ControlledOutput, 0), NONE(ControlledOutputVaList, 5), NONE(OutputPrompt, 0), NONE(OutputPromptVaList, 4), NONE(GetPromptText, 4),
	NONE(OutputCurrentState, 3), NONE(OutputVersionInformation, 2), NONE(GetNotifyEventHandle, 2), NONE(SetNotifyEventHandle, 3), NONE(Assemble, 5),
	NONE(Disassemble, 8), NONE(GetDisassembleEffectiveOffset, 2), NONE(OutputDisassembly, 6), NONE(OutputDisassemblyLines, 11),
	NONE(GetNearInstruction, 5), (const void *)stack_trace, NONE(GetReturnOffset, 2), NONE(OutputStackTrace, 5), (const void *)debuggee_type,
	(const void *)processor_type, (const void *)processor_type, NONE(GetNumberPossibleExecutingProcessorTypes, 2),
	NONE(GetPossibleExecutingProcessorTypes, 4), (const void *)processors, NONE(GetSystemVersion, 11), (const void *)page_size,
	(const void *)wide_pointers, NONE(ReadBugCheckData, 6), NONE(GetNumberSupportedProcessorTypes, 2), NONE(GetSupportedProcessorTypes, 4),
	NONE(GetProcessorTypeNames, 8), (const void *)processor_type, NONE(SetEffectiveProcessorType, 2), (const void *)execution_status,
	NONE(SetExecutionStatus, 2), NONE(GetCodeLevel, 2), NONE(SetCodeLevel, 2), NONE(GetEngineOptions, 2), NONE(AddEngineOptions, 2),
	NONE(RemoveEngineOptions, 2), NONE(SetEngineOptions, 2), NONE(GetSystemErrorControl, 3), NONE(SetSystemErrorControl, 3), NONE(GetTextMacro, 5),
	NONE(SetTextMacro, 3), NONE(GetRadix, 2), NONE(SetRadix, 2), NONE(Evaluate, 5), NONE(CoerceValue, 4), NONE(CoerceValues, 5), NONE(Execute, 4),
	NONE(ExecuteCommandFile, 4), NONE(GetNumberBreakpoints, 2), NONE(GetBreakpointByIndex, 3), NONE(GetBreakpointById, 3),
	NONE(GetBreakpointParameters, 5), NONE(AddBreakpoint, 4), NONE(RemoveBreakpoint, 2), NONE(AddExtension, 4), NONE(RemoveExtension, 3),
	NONE(GetExtensionByPath, 3), NONE(CallExtension, 5), NONE(GetExtensionFunction, 5), NONE(GetWindbgExtensionApis32, 2),
	NONE(GetWindbgExtensionApis64, 2), NONE(GetNumberEventFilters, 4), NONE(GetEventFilterText, 5), NONE(GetEventFilterCommand, 5),
	NONE(SetEventFilterCommand, 3), NONE(GetSpecificFilterParameters, 4), NONE(SetSpecificFilterParameters, 4), NONE(GetSpecificFilterArgument, 5),
	NONE(SetSpecificFilterArgument, 3), NONE(GetExceptionFilterParameters, 5), NONE(SetExceptionFilterParameters, 3),
	NONE(GetExceptionFilterSecondCommand, 5), NONE(SetExceptionFilterSecondCommand, 3), (const void *)wait_event, NONE(GetLastEventInformation, 10),
};
