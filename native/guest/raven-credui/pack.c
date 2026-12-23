/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Authentication buffers: a user name and a password in the form an interactive sign-in takes them (KERB_INTERACTIVE_UNLOCK_LOGON), with the
 * places of its texts counted from its start. A buffer is as wide as the pointers of the process that reads it. */
#include "credui.h"
#include <dpapi.h>

#ifndef CRED_PACK_PROTECTED_CREDENTIALS
#define CRED_PACK_PROTECTED_CREDENTIALS 1
#define CRED_PACK_WOW_BUFFER 2
#endif
#ifndef CRED_PACK_GENERIC_CREDENTIALS
#define CRED_PACK_GENERIC_CREDENTIALS 4
#define CRED_PACK_ID_PROVIDER_CREDENTIALS 8
#endif

enum { interactive_logon = 2, domain_field = 0, user_field = 1, password_field = 2, field_count = 3 };

static const WCHAR protected_mark[] = L"@@R";

static DWORD pointer_width(DWORD flags) { return flags & CRED_PACK_WOW_BUFFER ? 4 : sizeof(void *); }

/* The kind of sign-in, the texts and the number of the session. */
static DWORD head_size(DWORD width) { return width + field_count * 2 * width + 8; }

/* ---- protection ---- */

/* The password sealed for the account, as text: a mark of its own and two letters for each byte. */
static WCHAR *protect(const WCHAR *password)
{
	DATA_BLOB plain = {(lstrlenW(password) + 1) * sizeof *password, (BYTE *)password}, sealed;
	WCHAR *text;
	DWORD index;

	if (!CryptProtectData(&plain, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &sealed))
		return NULL;
	text = allocate((ARRAYSIZE(protected_mark) + 2 * sealed.cbData) * sizeof *text);
	if (text) {
		WCHAR *at = text + ARRAYSIZE(protected_mark) - 1;

		lstrcpyW(text, protected_mark);
		for (index = 0; index < sealed.cbData; ++index) {
			*at++ = L'A' + (sealed.pbData[index] >> 4);
			*at++ = L'A' + (sealed.pbData[index] & 15);
		}
	}
	LocalFree(sealed.pbData);
	return text;
}

/* The password behind a protected one; NULL when the text is none. */
static WCHAR *unprotect(const WCHAR *text)
{
	const int mark = ARRAYSIZE(protected_mark) - 1, length = lstrlenW(text) - mark;
	DATA_BLOB sealed, plain;
	WCHAR *password = NULL;
	int index;

	for (index = 0; index < mark; ++index)
		if (text[index] != protected_mark[index])
			return NULL;
	if (length <= 0 || length % 2)
		return NULL;
	sealed.cbData = length / 2;
	sealed.pbData = allocate(sealed.cbData);
	if (!sealed.pbData)
		return NULL;
	for (index = 0; index < length; ++index) {
		const WCHAR letter = text[mark + index] - L'A';

		if (letter > 15) {
			release(sealed.pbData);
			return NULL;
		}
		sealed.pbData[index / 2] |= index % 2 ? letter : letter << 4;
	}
	if (CryptUnprotectData(&sealed, NULL, NULL, NULL, NULL, CRYPTPROTECT_UI_FORBIDDEN, &plain)) {
		password = allocate(plain.cbData + sizeof *password);
		if (password)
			CopyMemory(password, plain.pbData, plain.cbData);
		SecureZeroMemory(plain.pbData, plain.cbData);
		LocalFree(plain.pbData);
	}
	release(sealed.pbData);
	return password;
}

/* ---- packing ---- */

static void put_field(BYTE *buffer, DWORD width, int field, const WCHAR *text, DWORD *at)
{
	const DWORD size = lstrlenW(text) * sizeof *text;
	BYTE *const place = buffer + width + field * 2 * width;

	*(USHORT *)place = *(USHORT *)(place + 2) = (USHORT)size;
	*(DWORD *)(place + width) = *at;
	CopyMemory(buffer + *at, text, size);
	*at += size;
}

static BOOL pack(DWORD flags, const WCHAR *user, const WCHAR *password, BYTE *buffer, DWORD *room)
{
	const DWORD width = pointer_width(flags);
	const DWORD needed = head_size(width) + (lstrlenW(user) + lstrlenW(password)) * sizeof(WCHAR);
	const DWORD given = *room;
	DWORD at = head_size(width);

	/* The length of a text is told in two bytes. */
	if (lstrlenW(user) > CREDUI_MAX_USERNAME_LENGTH || lstrlenW(password) > 0x7fff)
		return fail(ERROR_INVALID_PARAMETER);
	*room = needed;
	if (!buffer || given < needed)
		return fail(ERROR_INSUFFICIENT_BUFFER);
	ZeroMemory(buffer, at);
	*(DWORD *)buffer = interactive_logon;
	put_field(buffer, width, domain_field, L"", &at);
	put_field(buffer, width, user_field, user, &at);
	put_field(buffer, width, password_field, password, &at);
	return TRUE;
}

EXPORT BOOL WINAPI CredPackAuthenticationBufferW(DWORD flags, LPWSTR user, LPWSTR password, PBYTE buffer, DWORD *room)
{
	WCHAR *sealed;
	BOOL done;

	if (!user || !password || !room)
		return fail(ERROR_INVALID_PARAMETER);
	/* Accounts of identity providers have buffers of a form only those know. */
	if (flags & CRED_PACK_ID_PROVIDER_CREDENTIALS)
		return fail(ERROR_NOT_SUPPORTED);
	if (!(flags & CRED_PACK_PROTECTED_CREDENTIALS))
		return pack(flags, user, password, buffer, room);
	sealed = protect(password);
	if (!sealed)
		return FALSE;
	done = pack(flags, user, sealed, buffer, room);
	release(sealed);
	return done;
}

EXPORT BOOL WINAPI CredPackAuthenticationBufferA(DWORD flags, LPSTR user, LPSTR password, PBYTE buffer, DWORD *room)
{
	WCHAR *const wide_user = widen(user), *const wide_password = widen(password);
	const BOOL done = CredPackAuthenticationBufferW(flags, wide_user, wide_password, buffer, room);

	release(wide_user);
	wipe_text(wide_password);
	return done;
}

/* ---- unpacking ---- */

static WCHAR *get_field(const BYTE *buffer, DWORD size, DWORD width, int field)
{
	const BYTE *const place = buffer + width + field * 2 * width;
	const DWORD length = *(const USHORT *)place, at = *(const DWORD *)(place + width);
	WCHAR *text;

	if (length % sizeof *text || at > size || length > size - at || (length && at < head_size(width) - 8)) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return NULL;
	}
	text = allocate(length + sizeof *text);
	if (text)
		CopyMemory(text, buffer + at, length);
	return text;
}

struct unpacked {
	WCHAR *user, *domain, *password;
};

static void free_unpacked(struct unpacked *parts)
{
	const DWORD error = GetLastError();

	release(parts->user);
	release(parts->domain);
	wipe_text(parts->password);
	SetLastError(error);
}
