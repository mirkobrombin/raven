/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * What the sources of raven-ntdll.dll share: the native API's types, and how its functions stand on the Win32 ones. */
#ifndef RAVEN_NTDLL_PRIVATE_H
#define RAVEN_NTDLL_PRIVATE_H

#define WIN32_LEAN_AND_MEAN
#define WIN32_NO_STATUS
#include <windows.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>
#include <stddef.h>

typedef LONG NTSTATUS;
#define NT_SUCCESS(status) ((NTSTATUS)(status) >= 0)
#define NATIVE(type) __declspec(dllexport) type NTAPI
#define NATIVE_C(type) __declspec(dllexport) type __cdecl

typedef struct {
	USHORT Length, MaximumLength;
	WCHAR *Buffer;
} UNICODE_STRING;

typedef struct {
	USHORT Length, MaximumLength;
	char *Buffer;
} ANSI_STRING;

typedef struct {
	ULONG Length;
	HANDLE RootDirectory;
	const UNICODE_STRING *ObjectName;
	ULONG Attributes;
	void *SecurityDescriptor, *SecurityQualityOfService;
} OBJECT_ATTRIBUTES;

typedef struct {
	union {
		NTSTATUS Status;
		void *Pointer;
	};
	ULONG_PTR Information;
} IO_STATUS_BLOCK;

/* The native status of the calling thread's last Win32 error, and of a Win32 call that answers whether it worked. */
NTSTATUS last_status(void);
NTSTATUS status_of(DWORD error);
static inline NTSTATUS done(BOOL worked) { return worked ? STATUS_SUCCESS : last_status(); }

static inline void *allocate(SIZE_T size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }
static inline void release(void *memory) { HeapFree(GetProcessHeap(), 0, memory); }

/* A null-terminated copy of a counted string from the process heap; NULL without memory. */
WCHAR *copy_counted(const UNICODE_STRING *text);

/* A character in upper case, as the native API compares names. */
WCHAR upper_character(WCHAR character);

NATIVE(NTSTATUS) RtlInitUnicodeStringEx(UNICODE_STRING *target, const WCHAR *source);
NATIVE(BOOLEAN) RtlCreateUnicodeString(UNICODE_STRING *target, const WCHAR *source);
NATIVE(WCHAR) RtlDowncaseUnicodeChar(WCHAR character);
NATIVE(NTSTATUS) RtlExpandEnvironmentStrings(WCHAR *block, const WCHAR *source, SIZE_T length, WCHAR *target, SIZE_T room, SIZE_T *needed);

#endif
