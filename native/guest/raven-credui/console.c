/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Asking for a user name and a password on the console. */
#include "credui.h"

static void say(const WCHAR *text)
{
	DWORD written;

	WriteConsoleW(GetStdHandle(STD_OUTPUT_HANDLE), text, lstrlenW(text), &written, NULL);
}

/* A line the user types, which for a password is not shown. */
static DWORD read_line(WCHAR *out, ULONG room, BOOL shown)
{
	const HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
	DWORD mode, count = 0, status = ERROR_SUCCESS;
	WCHAR *line;

	if (!GetConsoleMode(input, &mode))
		return GetLastError();
	line = allocate((room + 2) * sizeof *line);
	if (!line)
		return ERROR_NOT_ENOUGH_MEMORY;
	SetConsoleMode(input, ENABLE_LINE_INPUT | ENABLE_PROCESSED_INPUT | (shown ? ENABLE_ECHO_INPUT : 0));
	if (!ReadConsoleW(input, line, room + 1, &count, NULL))
		status = GetLastError();
	SetConsoleMode(input, mode);
	if (!shown)
		say(L"\n");
	while (count && (line[count - 1] == L'\n' || line[count - 1] == L'\r'))
		--count;
	line[count] = 0;
	if (!status && count >= room)
		status = ERROR_INSUFFICIENT_BUFFER;
	if (!status)
		lstrcpyW(out, line);
	SecureZeroMemory(line, (room + 2) * sizeof *line);
	release(line);
	return status;
}

EXPORT DWORD WINAPI CredUICmdLinePromptForCredentialsW(PCWSTR target, PCtxtHandle context, DWORD error, PWSTR user, ULONG user_room, PWSTR password,
	ULONG password_room, PBOOL save, DWORD flags)
{
	DWORD status = ERROR_SUCCESS;

	if (!target || !user || !password || user_room < 2 || password_room < 2 || user_room > CREDUI_MAX_USERNAME_LENGTH + 1 ||
		password_room > CREDUI_MAX_PASSWORD_LENGTH + 1 || (flags & CREDUI_FLAGS_SHOW_SAVE_CHECK_BOX && !save))
		return ERROR_INVALID_PARAMETER;
	if (!user[0] && !(flags & CREDUI_FLAGS_PASSWORD_ONLY_OK)) {
		say(L"Enter the user name for '");
		say(target);
		say(L"': ");
		status = read_line(user, user_room, TRUE);
	}
	if (!status) {
		say(L"Enter the password for ");
		say(user[0] ? user : target);
		say(L": ");
		status = read_line(password, password_room, FALSE);
	}
	if (!status && flags & CREDUI_FLAGS_SHOW_SAVE_CHECK_BOX) {
		WCHAR answer[16];

		say(L"Do you want to save this password (y/n)? ");
		status = read_line(answer, ARRAYSIZE(answer), TRUE);
		*save = !status && (answer[0] == L'y' || answer[0] == L'Y');
	}
	return status;
}

EXPORT DWORD WINAPI CredUICmdLinePromptForCredentialsA(PCSTR target, PCtxtHandle context, DWORD error, PSTR user, ULONG user_room, PSTR password,
	ULONG password_room, PBOOL save, DWORD flags)
{
	struct question *question;
	WCHAR *wide_target, *wide_user;
	DWORD status = ERROR_INVALID_PARAMETER;

	if (!target || !user || !password)
		return status;
	question = allocate(sizeof *question);
	wide_target = widen(target);
	wide_user = widen(user);
	if (question && wide_target && wide_user) {
		lstrcpynW(question->user, wide_user, ARRAYSIZE(question->user));
		status = CredUICmdLinePromptForCredentialsW(wide_target, context, error, question->user, user_room, question->password, password_room, save, flags);
		if (!status && (narrow(question->user, user, user_room) > user_room || narrow(question->password, password, password_room) > password_room))
			status = ERROR_INSUFFICIENT_BUFFER;
	}
	if (question)
		SecureZeroMemory(question, sizeof *question);
	release(question);
	release(wide_target);
	release(wide_user);
	return status;
}
