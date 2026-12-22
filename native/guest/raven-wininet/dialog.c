/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "internet.h"

/* InternetErrorDlg: asks the user for a name and a password, or whether to go on in spite of what is wrong with a server's certificate. */

#define NAME_FIELD 101
#define PASSWORD_FIELD 102

struct template {
	WORD words[512];
	DWORD count;
};

static void put_word(struct template *to, WORD value)
{
	if (to->count < ARRAYSIZE(to->words))
		to->words[to->count++] = value;
}

static void put_string(struct template *to, const WCHAR *text)
{
	do
		put_word(to, *text);
	while (*text++);
}

/* One control; the classes of the system have numbers. */
static void put_control(struct template *to, DWORD style, short x, short y, short width, short height, WORD id, WORD kind, const WCHAR *text)
{
	to->count += to->count & 1;
	style |= WS_CHILD | WS_VISIBLE;
	put_word(to, LOWORD(style));
	put_word(to, HIWORD(style));
	put_word(to, 0);
	put_word(to, 0);
	put_word(to, x);
	put_word(to, y);
	put_word(to, width);
	put_word(to, height);
	put_word(to, id);
	put_word(to, 0xffff);
	put_word(to, kind);
	put_string(to, text);
	put_word(to, 0);
}

struct credentials {
	struct handle *holder;
	const WCHAR *prompt;
};

static INT_PTR CALLBACK credentials_procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
	struct credentials *const asked = (struct credentials *)GetWindowLongPtrW(window, DWLP_USER);
	if (message == WM_INITDIALOG) {
		const struct credentials *const given = (const struct credentials *)lparam;
		SetWindowLongPtrW(window, DWLP_USER, lparam);
		if (given->holder->user)
			SetDlgItemTextW(window, NAME_FIELD, given->holder->user);
		return TRUE;
	}
	if (message == WM_COMMAND && LOWORD(wparam) == IDCANCEL) {
		EndDialog(window, IDCANCEL);
		return TRUE;
	}
	if (message == WM_COMMAND && LOWORD(wparam) == IDOK) {
		WCHAR user[256], password[256];
		GetDlgItemTextW(window, NAME_FIELD, user, ARRAYSIZE(user));
		GetDlgItemTextW(window, PASSWORD_FIELD, password, ARRAYSIZE(password));
		give_back(asked->holder->user);
		give_back(asked->holder->password);
		asked->holder->user = copy_text(user);
		asked->holder->password = copy_text(password);
		SecureZeroMemory(password, sizeof password);
		EndDialog(window, IDOK);
		return TRUE;
	}
	return FALSE;
}

/* What a server or a proxy calls the place that wants a password. */
static WCHAR *realm_of(const struct handle *request, BOOL proxy)
{
	const WCHAR *at = find_header(&request->answered, proxy ? L"Proxy-Authenticate" : L"WWW-Authenticate", 0), *end;
	for (; at && *at; ++at)
		if (starts_with(at, L"realm=\"")) {
			at += 7;
			for (end = at; *end && *end != L'"'; ++end)
				;
			return copy_part(at, end - at);
		}
	return NULL;
}
