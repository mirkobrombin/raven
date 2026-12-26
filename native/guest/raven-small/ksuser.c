/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* ksuser.dll: pins, clocks, allocators and nodes of a kernel streaming filter. Each is a file opened below the filter's, whose name is the
 * identifier of its kind and the bytes that describe it. */
#include <windows.h>
#include <winternl.h>
#include <objbase.h>
#include <stddef.h>

#define EXPORT __declspec(dllexport)

static const WCHAR pin_kind[] = L"{146F1A80-4791-11D0-A5D6-28DB04C10000}\\", clock_kind[] = L"{53172480-4791-11D0-A5D6-28DB04C10000}\\",
	allocator_kind[] = L"{642F5D00-4791-11D0-A5D6-28DB04C10000}\\", node_kind[] = L"{0621061A-EE75-11D0-B915-00A0C9223196}\\";

/* How a pin is connected; the format of its data comes behind it and starts with its own size. */
typedef struct {
	struct {
		GUID set;
		ULONG id, flags;
	} face, medium;
	ULONG pin;
	HANDLE other;
	ULONG priority_class, priority;
} pin_connection;

static DWORD create(HANDLE parent, const WCHAR *kind, const void *description, SIZE_T size, ACCESS_MASK access, HANDLE *made)
{
	const SIZE_T kind_size = lstrlenW(kind) * sizeof(WCHAR);
	*made = INVALID_HANDLE_VALUE;
	if (size > 0xfffe - kind_size)
		return ERROR_INVALID_PARAMETER;
	WCHAR *const name = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, kind_size + size + sizeof(WCHAR));
	if (!name)
		return ERROR_NOT_ENOUGH_MEMORY;
	CopyMemory(name, kind, kind_size);
	CopyMemory((BYTE *)name + kind_size, description, size);
	UNICODE_STRING text = {(USHORT)(kind_size + size), (USHORT)(kind_size + size), name};
	OBJECT_ATTRIBUTES attributes;
	IO_STATUS_BLOCK result;
	HANDLE handle;
	InitializeObjectAttributes(&attributes, &text, OBJ_CASE_INSENSITIVE, parent, NULL);
	const NTSTATUS status = NtCreateFile(&handle, access, &attributes, &result, NULL, FILE_ATTRIBUTE_NORMAL, 0, FILE_OPEN, 0, NULL, 0);
	HeapFree(GetProcessHeap(), 0, name);
	if (!NT_SUCCESS(status))
		return RtlNtStatusToDosError(status);
	*made = handle;
	return ERROR_SUCCESS;
}

EXPORT DWORD WINAPI KsCreatePin(HANDLE filter, pin_connection *connection, ACCESS_MASK access, HANDLE *made)
{
	const ULONG format = *(const ULONG *)(connection + 1);
	return create(filter, pin_kind, connection, sizeof *connection + (SIZE_T)format, access, made);
}

/* The bytes that describe the others are of a fixed size: six numbers, one number, and two numbers after the identifier of the node. */
EXPORT DWORD WINAPI KsCreateAllocator(HANDLE pin, void *framing, HANDLE *made)
{
	return create(pin, allocator_kind, framing, 6 * sizeof(ULONG), GENERIC_READ, made);
}

EXPORT DWORD WINAPI KsCreateClock(HANDLE pin, void *clock, HANDLE *made) { return create(pin, clock_kind, clock, sizeof(ULONG), GENERIC_READ, made); }

EXPORT DWORD WINAPI KsCreateTopologyNode(HANDLE filter, void *node, ACCESS_MASK access, HANDLE *made)
{
	return create(filter, node_kind, node, 2 * sizeof(ULONG), access, made);
}

/* The later forms answer with a result and want the calling thread to belong to an apartment. */
static HRESULT ready(HANDLE parent, HANDLE *made)
{
	APTTYPE kind;
	APTTYPEQUALIFIER qualifier;
	if (parent == INVALID_HANDLE_VALUE || !made)
		return E_INVALIDARG;
	*made = INVALID_HANDLE_VALUE;
	const HRESULT error = CoGetApartmentType(&kind, &qualifier);
	SetLastError(ERROR_SUCCESS);
	return error;
}

EXPORT HRESULT WINAPI KsCreatePin2(HANDLE filter, pin_connection *connection, ACCESS_MASK access, HANDLE *made)
{
	const HRESULT error = ready(filter, made);
	return FAILED(error) ? error : HRESULT_FROM_WIN32(KsCreatePin(filter, connection, access, made));
}

EXPORT HRESULT WINAPI KsCreateAllocator2(HANDLE pin, void *framing, HANDLE *made)
{
	const HRESULT error = ready(pin, made);
	return FAILED(error) ? error : HRESULT_FROM_WIN32(KsCreateAllocator(pin, framing, made));
}

EXPORT HRESULT WINAPI KsCreateClock2(HANDLE pin, void *clock, HANDLE *made)
{
	const HRESULT error = ready(pin, made);
	return FAILED(error) ? error : HRESULT_FROM_WIN32(KsCreateClock(pin, clock, made));
}

EXPORT HRESULT WINAPI KsCreateTopologyNode2(HANDLE filter, void *node, ACCESS_MASK access, HANDLE *made)
{
	const HRESULT error = ready(filter, made);
	return FAILED(error) ? error : HRESULT_FROM_WIN32(KsCreateTopologyNode(filter, node, access, made));
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved)
{
	(void)reserved;
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(module);
	return TRUE;
}
