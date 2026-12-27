/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "raven_rtl.h"

/* The kernel32 functions a 32-bit program calls most often, run in the guest as Windows runs them in user mode. The runtime forwards
 * kernel32's exports of these names here; what needs the runtime goes on to its own functions, which kernelbase exports under the same
 * names (x86-kernelbase.def). */

#define TEB32(offset) __readfsdword(offset)
#define LAST_ERROR 0x34
#define TLS_SLOTS 0xe10

/* ---- critical sections: the program's own memory says who holds one. LockCount is -1 while it is free, -2 while a thread holds it and
   -6 while others also wait for it in the runtime, which marks it so. ---- */
#define SECTION_FREE (-1)
#define SECTION_HELD (-2)

static BOOL section_taken(PRTL_CRITICAL_SECTION section, HANDLE self)
{
	if (section->OwningThread == self) {
		section->RecursionCount++;
		return TRUE;
	}
	if (InterlockedCompareExchange(&section->LockCount, SECTION_HELD, SECTION_FREE) != SECTION_FREE)
		return FALSE;
	section->OwningThread = self;
	section->RecursionCount = 1;
	return TRUE;
}

VOID WINAPI RavenEnterCriticalSection(PRTL_CRITICAL_SECTION section)
{
	if (!section_taken(section, (HANDLE)TEB32(0x24)))
		EnterCriticalSection(section);
}

BOOL WINAPI raven_try_section(PRTL_CRITICAL_SECTION section)
{
	/* A count that is not negative is of memory nobody set up, which the runtime takes for a free section. */
	return section_taken(section, (HANDLE)TEB32(0x24)) || (section->LockCount >= 0 && TryEnterCriticalSection(section));
}

VOID WINAPI RavenLeaveCriticalSection(PRTL_CRITICAL_SECTION section)
{
	if (section->RecursionCount > 1) {
		section->RecursionCount--;
		return;
	}
	section->RecursionCount = 0;
	section->OwningThread = NULL;
	if (InterlockedCompareExchange(&section->LockCount, SECTION_FREE, SECTION_HELD) != SECTION_HELD)
		LeaveCriticalSection(section);
}

/* ---- the waits and wakes of kernel.c's locks: for ever, or for a time counted from now ---- */
NTSTATUS NTAPI RavenRtlWaitOnAddress(volatile VOID *address, PVOID compare, SIZE_T size, PLARGE_INTEGER timeout)
{
	const DWORD milliseconds = timeout ? (DWORD)(-timeout->QuadPart / 10000) : INFINITE;
	return WaitOnAddress(address, compare, size, milliseconds) ? STATUS_SUCCESS : STATUS_TIMEOUT;
}

VOID NTAPI RavenRtlWakeAddressSingle(PVOID address) { WakeByAddressSingle(address); }
VOID NTAPI RavenRtlWakeAddressAll(PVOID address) { WakeByAddressAll(address); }

/* ---- the thread's own block ---- */
DWORD WINAPI raven_last_error(VOID) { return TEB32(LAST_ERROR); }
VOID WINAPI raven_set_last_error(DWORD error) { __writefsdword(LAST_ERROR, error); }
DWORD WINAPI raven_thread_id(VOID) { return TEB32(0x24); }
DWORD WINAPI raven_process_id(VOID) { return TEB32(0x20); }

/* The first 64 slots are in the block; the runtime keeps the others. */
PVOID WINAPI raven_tls_value(DWORD index)
{
	if (index >= 64)
		return TlsGetValue(index);
	__writefsdword(LAST_ERROR, 0);
	return (PVOID)TEB32(TLS_SLOTS + index * 4);
}

BOOL WINAPI raven_set_tls_value(DWORD index, PVOID value)
{
	if (index >= 64)
		return TlsSetValue(index, value);
	__writefsdword(TLS_SLOTS + index * 4, (DWORD)value);
	return TRUE;
}

/* number * numerator / denominator, rounded to the nearest, halves away from zero; -1 for what no int holds. */
int WINAPI raven_mul_div(int number, int numerator, int denominator)
{
	const LONGLONG product = (LONGLONG)number * numerator, divisor = denominator < 0 ? -(LONGLONG)denominator : denominator;
	if (!divisor)
		return -1;
	const LONGLONG quotient = ((product < 0 ? -product : product) + divisor / 2) / divisor;
	const LONGLONG value = (product < 0) != (denominator < 0) ? -quotient : quotient;
	return value == (int)value ? (int)value : -1;
}

/* ---- text ---- */
int WINAPI raven_length_w(LPCWSTR text)
{
	int length = 0;
	if (text)
		while (text[length]) ++length;
	return length;
}

int WINAPI raven_length_a(LPCSTR text)
{
	int length = 0;
	if (text)
		while (text[length]) ++length;
	return length;
}

/* The pages whose first 128 characters are ASCII whatever the system's language is: its own, the thread's, 1252 and UTF-8. */
static BOOL plain_page(UINT page)
{
	return page == CP_ACP || page == CP_OEMCP || page == CP_THREAD_ACP || page == 1252 || page == CP_UTF8;
}

/* A text of ASCII characters alone is copied here, or counted; any other, and every call that fails, is the runtime's. */
int WINAPI raven_to_wide(UINT page, DWORD flags, LPCSTR text, int length, LPWSTR into, int capacity)
{
	int count = 0;
	if (!text || !length || length < -1 || flags || !plain_page(page) || capacity < 0 || (capacity && !into) || (const void *)text == into)
		return MultiByteToWideChar(page, flags, text, length, into, capacity);
	do {
		if (text[count] < 0)
			return MultiByteToWideChar(page, flags, text, length, into, capacity);
	} while (length == -1 ? text[count++] : ++count < length);
	if (!capacity)
		return count;
	if (count > capacity)
		return MultiByteToWideChar(page, flags, text, length, into, capacity);
	for (int at = 0; at < count; ++at) into[at] = text[at];
	return count;
}

int WINAPI raven_to_bytes(UINT page, DWORD flags, LPCWSTR text, int length, LPSTR into, int capacity, LPCSTR other, LPBOOL replaced)
{
	int count = 0;
	if (!text || !length || length < -1 || flags || !plain_page(page) || capacity < 0 || (capacity && !into) || (const void *)text == into ||
		other || replaced)
		return WideCharToMultiByte(page, flags, text, length, into, capacity, other, replaced);
	do {
		if (text[count] >= 0x80)
			return WideCharToMultiByte(page, flags, text, length, into, capacity, other, replaced);
	} while (length == -1 ? text[count++] : ++count < length);
	if (!capacity)
		return count;
	if (count > capacity)
		return WideCharToMultiByte(page, flags, text, length, into, capacity, other, replaced);
	for (int at = 0; at < count; ++at) into[at] = (CHAR)text[at];
	return count;
}

/* Upper and lower case of ASCII characters, which no language changes unless LCMAP_LINGUISTIC_CASING asks for it; anything else, and
   every call that fails, is the runtime's. The text may be mapped in place. */
int WINAPI raven_map_text(LCID locale, DWORD flags, LPCWSTR text, int length, LPWSTR into, int capacity)
{
	const WCHAR first = flags == LCMAP_UPPERCASE ? 'a' : 'A';
	int count = 0;
	if (!text || !length || length < -1 || (flags != LCMAP_UPPERCASE && flags != LCMAP_LOWERCASE) || capacity < 0 || (capacity && !into) ||
		(into > text && into < text + capacity))
		return LCMapStringW(locale, flags, text, length, into, capacity);
	do {
		if (text[count] >= 0x80)
			return LCMapStringW(locale, flags, text, length, into, capacity);
	} while (length == -1 ? text[count++] : ++count < length);
	if (!capacity)
		return count;
	if (count > capacity)
		return LCMapStringW(locale, flags, text, length, into, capacity);
	for (int at = 0; at < count; ++at) into[at] = (WCHAR)(text[at] - first) < 26 ? text[at] ^ 0x20 : text[at];
	return count;
}
