/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include <initguid.h>
#include "dbgeng.h"

/* The debugger engine, as far as a program uses it to look at a process without stopping at its events: its own, to name the calls that
 * led to an error, or another one. What it knows of symbols comes from dbghelp.dll. It does not debug: no breakpoints, no commands. */

static const struct { const IID *iid; const void *const *methods; } known[FACES] = {
	{&IID_IDebugClient, client_methods}, {&IID_IDebugControl, control_methods}, {&IID_IDebugSymbols, symbol_methods},
	{&IID_IDebugDataSpaces, data_methods}, {&IID_IDebugSystemObjects, system_methods},
};

#ifdef _WIN64
#define LACK(words) HRESULT lacking_##words(void) { return E_NOTIMPL; }
#else
#define LACK(words) __attribute__((naked)) HRESULT lacking_##words(void) { __asm__("movl $0x80004001, %eax\n\tret $4*" #words); }
#endif
LACK(0) LACK(1) LACK(2) LACK(3) LACK(4) LACK(5) LACK(6) LACK(7) LACK(8) LACK(9) LACK(10) LACK(11) LACK(13)

HRESULT last_failure(void)
{
	const DWORD error = GetLastError();
	return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
}

HRESULT give_text(const char *text, char *buffer, ULONG size, ULONG *needed)
{
	const ULONG length = (ULONG)lstrlenA(text) + 1;
	if (needed)
		*needed = length;
	if (!buffer)
		return S_OK;
	if (size)
		lstrcpynA(buffer, text, (int)size);
	return size >= length ? S_OK : S_FALSE;
}

METHOD face_query(face *this, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	int index = 0;
	while (index < FACES && !IsEqualGUID(iid, known[index].iid))
		++index;
	if (IsEqualGUID(iid, &IID_IUnknown))
		index = CLIENT;
	if (index == FACES)
		return E_NOINTERFACE;
	*out = &this->of->faces[index];
	face_keep(this);
	return S_OK;
}

HRESULT WINAPI DebugCreate(REFIID iid, void **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	client *made = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	for (int index = 0; index < FACES; ++index)
		made->faces[index] = (face){known[index].methods, made};
	made->output_mask = DEBUG_OUTPUT_NORMAL;
	/* face_drop() counts the clients down. */
	InterlockedIncrement(&clients);
	made->references = 1;
	const HRESULT result = face_query(made->faces, iid, out);
	face_drop(made->faces);
	return result;
}

HRESULT WINAPI DebugCreateEx(REFIID iid, DWORD options, void **out) { return DebugCreate(iid, out); }

/* No debugging server runs anywhere. */
HRESULT WINAPI DebugConnect(const char *options, REFIID iid, void **out)
{
	if (out)
		*out = NULL;
	return HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE);
}

HRESULT WINAPI DebugConnectWide(const WCHAR *options, REFIID iid, void **out) { return DebugConnect(NULL, iid, out); }
