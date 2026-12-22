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

static BOOL ask_credentials(HWND owner, struct handle *request, BOOL proxy)
{
	struct credentials asked = {proxy ? session_of(request) : request, NULL};
	/* A dialog's description has to start at a multiple of four. */
	struct template __attribute__((aligned(4))) template = {{0}, 0};
	const DWORD style = DS_MODALFRAME | DS_CENTER | DS_SETFONT | WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE;
	WCHAR *realm = realm_of(request, proxy);
	struct text prompt = {0};
	INT_PTR answer;
	add_text(&prompt, proxy ? L"The proxy server" : L"The server ");
	add_text(&prompt, proxy ? L"" : request->host);
	add_text(&prompt, L" asks for a user name and a password.");
	if (realm && realm[0]) {
		add_text(&prompt, L"\nIt says: ");
		/* Kept short, as the text is the server's. */
		add_part(&prompt, realm, lstrlenW(realm) > 100 ? 100 : lstrlenW(realm));
	}
	put_word(&template, LOWORD(style));
	put_word(&template, HIWORD(style));
	put_word(&template, 0);
	put_word(&template, 0);
	put_word(&template, 7);
	put_word(&template, 0);
	put_word(&template, 0);
	put_word(&template, 220);
	put_word(&template, 104);
	put_word(&template, 0);
	put_word(&template, 0);
	put_string(&template, L"Password needed");
	put_word(&template, 8);
	put_string(&template, L"MS Shell Dlg");
	put_control(&template, SS_LEFT | SS_NOPREFIX, 7, 7, 206, 26, (WORD)-1, 0x82, prompt.data && prompt.length < 256 ? prompt.data : L"");
	put_control(&template, SS_LEFT, 7, 40, 60, 8, (WORD)-1, 0x82, L"&User name:");
	put_control(&template, WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, 70, 38, 143, 12, NAME_FIELD, 0x81, L"");
	put_control(&template, SS_LEFT, 7, 58, 60, 8, (WORD)-1, 0x82, L"&Password:");
	put_control(&template, WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD, 70, 56, 143, 12, PASSWORD_FIELD, 0x81, L"");
	put_control(&template, BS_DEFPUSHBUTTON | WS_TABSTOP, 108, 82, 50, 14, IDOK, 0x80, L"OK");
	put_control(&template, BS_PUSHBUTTON | WS_TABSTOP, 163, 82, 50, 14, IDCANCEL, 0x80, L"Cancel");
	answer = DialogBoxIndirectParamW(this_module, (const DLGTEMPLATE *)template.words, owner, credentials_procedure, (LPARAM)&asked);
	give_back(prompt.data);
	give_back(realm);
	return answer == IDOK;
}

struct question {
	DWORD error, security;
	const WCHAR *text;
};

static const struct question questions[] = {
	{ERROR_INTERNET_INVALID_CA, SECURITY_FLAG_IGNORE_UNKNOWN_CA, L"The security certificate was issued by an authority that is not trusted."},
	{ERROR_INTERNET_SEC_CERT_CN_INVALID, SECURITY_FLAG_IGNORE_CERT_CN_INVALID, L"The name on the security certificate is not the name of the site."},
	{ERROR_INTERNET_SEC_CERT_DATE_INVALID, SECURITY_FLAG_IGNORE_CERT_DATE_INVALID, L"The security certificate has expired or is not valid yet."},
	{ERROR_INTERNET_SEC_CERT_REV_FAILED, SECURITY_FLAG_IGNORE_REVOCATION, L"Whether the security certificate has been revoked could not be checked."},
	{ERROR_INTERNET_SEC_CERT_ERRORS, SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_CN_INVALID | SECURITY_FLAG_IGNORE_CERT_DATE_INVALID |
		SECURITY_FLAG_IGNORE_WRONG_USAGE, L"There are problems with the security certificate."},
	{ERROR_INTERNET_HTTP_TO_HTTPS_ON_REDIR, 0, L"You are about to go to a secure page."},
	{ERROR_INTERNET_HTTPS_TO_HTTP_ON_REDIR, 0, L"You are about to leave a secure page. Others may see what you send."},
	{ERROR_INTERNET_MIXED_SECURITY, 0, L"Parts of this page are not secure."},
	{ERROR_INTERNET_POST_IS_NON_SECURE, 0, L"What you are sending is not protected, and others may see it."},
	{ERROR_INTERNET_CHG_POST_IS_NON_SECURE, 0, L"What you are sending is not protected, and others may see it."},
};

static DWORD ask_question(HWND owner, struct handle *request, const struct question *question, DWORD flags)
{
	struct text text = {0};
	int answer;
	/* Without a window nobody has agreed to anything. */
	if (flags & FLAGS_ERROR_UI_FLAGS_NO_UI)
		return ERROR_CANCELLED;
	add_text(&text, request && request->host ? request->host : L"");
	add_text(&text, request && request->host ? L"\n\n" : L"");
	add_text(&text, question->text);
	add_text(&text, L"\n\nDo you want to continue?");
	answer = MessageBoxW(owner, text.data, L"Security", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
	give_back(text.data);
	if (answer != IDYES)
		return ERROR_CANCELLED;
	if (request && (flags & FLAGS_ERROR_UI_FLAGS_CHANGE_OPTIONS))
		request->security |= question->security;
	return ERROR_SUCCESS;
}

DWORD WINAPI InternetErrorDlg(HWND owner, HINTERNET name, DWORD error, DWORD flags, LPVOID *data)
{
	struct handle *request = name ? hold(name, INTERNET_HANDLE_TYPE_HTTP_REQUEST) : NULL;
	DWORD result = error;
	if (name && !request)
		return ERROR_INVALID_HANDLE;
	if (!owner && !(flags & FLAGS_ERROR_UI_FLAGS_NO_UI)) {
		release(request);
		return ERROR_INVALID_HANDLE;
	}
	/* A request that was answered may have failed all the same: the status tells that a password is wanted. */
	if (request && (error == ERROR_INTERNET_INCORRECT_PASSWORD || error == ERROR_INTERNET_LOGIN_FAILURE ||
		(error == ERROR_SUCCESS && (flags & FLAGS_ERROR_UI_FILTER_FOR_ERRORS)))) {
		const BOOL proxy = request->status == HTTP_STATUS_PROXY_AUTH_REQ;
		result = ERROR_SUCCESS;
		if ((proxy || request->status == HTTP_STATUS_DENIED) && !(flags & FLAGS_ERROR_UI_FLAGS_NO_UI) && ask_credentials(owner, request, proxy))
			result = ERROR_INTERNET_FORCE_RETRY;
	}
	for (DWORD index = 0; index < ARRAYSIZE(questions); ++index)
		if (questions[index].error == error)
			result = ask_question(owner, request, &questions[index], flags);
	release(request);
	return result;
}

/* ---- going from one page to another ---- */

static DWORD confirm_crossing(HWND owner, const WCHAR *from, const WCHAR *to, BOOL post)
{
	const BOOL was_secure = from && starts_with(from, L"https:"), secure = to && starts_with(to, L"https:");
	if (!was_secure || secure)
		return ERROR_SUCCESS;
	return ask_question(owner, NULL, &questions[post ? 8 : 6], 0);
}

DWORD WINAPI InternetConfirmZoneCrossingW(HWND owner, LPWSTR from, LPWSTR to, BOOL post) { return confirm_crossing(owner, from, to, post); }

DWORD WINAPI InternetConfirmZoneCrossingA(HWND owner, LPSTR from, LPSTR to, BOOL post)
{
	WCHAR *wide_from = widen(from), *wide_to = widen(to);
	const DWORD answer = confirm_crossing(owner, wide_from, wide_to, post);
	give_back(wide_from);
	give_back(wide_to);
	return answer;
}

#undef InternetConfirmZoneCrossing
DWORD WINAPI InternetConfirmZoneCrossing(HWND owner, LPSTR from, LPSTR to, BOOL post) { return InternetConfirmZoneCrossingA(owner, from, to, post); }
