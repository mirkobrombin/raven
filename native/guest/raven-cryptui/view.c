/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The windows of cryptui.dll that show a certificate or a revocation list, and the memory and text helpers of the library. */
#include "cryptui.h"
#include "../raven-dialogs/template.h"

#define DETAILS 101

HINSTANCE this_module;

BOOL fail(DWORD error)
{
	SetLastError(error);
	return FALSE;
}

void *allocate(SIZE_T size)
{
	void *const memory = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size);

	if (!memory)
		SetLastError(ERROR_NOT_ENOUGH_MEMORY);
	return memory;
}

void release(void *memory)
{
	if (memory)
		HeapFree(GetProcessHeap(), 0, memory);
}

WCHAR *widen(const char *text)
{
	const int size = text ? MultiByteToWideChar(CP_ACP, 0, text, -1, NULL, 0) : 0;
	WCHAR *const wide = size ? allocate(size * sizeof *wide) : NULL;

	if (wide)
		MultiByteToWideChar(CP_ACP, 0, text, -1, wide, size);
	return wide;
}

/* ---- texts ---- */

void add_text(struct text *to, const WCHAR *more)
{
	const DWORD length = lstrlenW(more);

	if (to->length + length + 1 > to->room) {
		const DWORD room = 2 * (to->length + length + 1);
		WCHAR *const data = allocate(room * sizeof *data);

		if (!data)
			return;
		if (to->data)
			lstrcpyW(data, to->data);
		release(to->data);
		to->data = data;
		to->room = room;
	}
	lstrcpyW(to->data + to->length, more);
	to->length += length;
}

void add_date(struct text *to, const FILETIME *when)
{
	WCHAR date[80];
	FILETIME local;
	SYSTEMTIME time;

	if (FileTimeToLocalFileTime(when, &local) && FileTimeToSystemTime(&local, &time) &&
		GetDateFormatW(LOCALE_USER_DEFAULT, DATE_SHORTDATE, &time, NULL, date, ARRAYSIZE(date)))
		add_text(to, date);
}

void add_name(struct text *to, const CERT_CONTEXT *certificate, DWORD flags)
{
	const DWORD size = CertGetNameStringW(certificate, CERT_NAME_SIMPLE_DISPLAY_TYPE, flags, NULL, NULL, 0);
	WCHAR *const name = allocate(size * sizeof *name);

	if (name && CertGetNameStringW(certificate, CERT_NAME_SIMPLE_DISPLAY_TYPE, flags, NULL, name, size) > 1)
		add_text(to, name);
	release(name);
}

static void add_full_name(struct text *to, const WCHAR *label, const CERT_NAME_BLOB *name)
{
	const DWORD form = CERT_X500_NAME_STR | CERT_NAME_STR_CRLF_FLAG;
	const DWORD size = CertNameToStrW(X509_ASN_ENCODING, (CERT_NAME_BLOB *)name, form, NULL, 0);
	WCHAR *const text = allocate(size * sizeof *text);

	add_text(to, label);
	if (text && CertNameToStrW(X509_ASN_ENCODING, (CERT_NAME_BLOB *)name, form, text, size))
		add_text(to, text);
	add_text(to, L"\r\n\r\n");
	release(text);
}
