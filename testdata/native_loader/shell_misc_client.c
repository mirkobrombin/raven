/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Small calls of shell32.dll, some of which have only a number on Windows, against what Windows answers. */
#include <windows.h>
#include <shlobj.h>
#include "measured_lines.h"
#include "shell_misc_answers.inc"

static HMODULE shell;
static WCHAR folder[MAX_PATH];

static void *call(const char *name, int number)
{
	void *found = (void *)GetProcAddress(shell, name);
	if (!found && number)
		found = (void *)GetProcAddress(shell, MAKEINTRESOURCEA(number));
	if (!found)
		note("%s is missing\n", name);
	return found;
}

static void quotes(void)
{
	static const WCHAR *const texts[] = {L"plain", L"two words", L"a;b", L"a,b", L"a^b", L"say \"x\"", L"", L" ", L"a&b", L"(a)", L"a'b", L"a=b", L"a%b", L"tab\tbed"};
	DWORD (WINAPI *const wide)(LPWSTR, DWORD) = call("CheckEscapesW", 0);
	if (!wide)
		return;
	for (int index = 0; index < (int)ARRAYSIZE(texts); ++index) {
		WCHAR text[64];
		lstrcpyW(text, texts[index]);
		const DWORD answer = wide(text, 64);
		/* A text that stays as it is answers nothing of use. */
		note("escapes %d: %u [%S]\n", index, answer < 100 ? answer : 0, text);
	}
	for (DWORD room = 8; room < 14; ++room) {
		WCHAR text[64] = L"two words";
		const DWORD answer = wide(text, room);
		note("room %u: %u [%S]\n", room, answer, text);
	}
}

static void variables(void)
{
	DWORD (WINAPI *const wide)(LPWSTR, UINT) = call("DoEnvironmentSubstW", 0);
	DWORD (WINAPI *const narrow)(LPSTR, UINT) = call("DoEnvironmentSubstA", 0);
	static const UINT rooms[] = {64, 14, 13, 12, 11, 4};
	SetEnvironmentVariableW(L"RAVEN_WORD", L"longer");
	if (!wide || !narrow)
		return;
	for (int index = 0; index < (int)ARRAYSIZE(rooms); ++index) {
		WCHAR text[64] = L"a %RAVEN_WORD% b %no%";
		char bytes[64] = "a %RAVEN_WORD% b %no%";
		text[index ? 14 : 21] = 0;
		bytes[index ? 14 : 21] = 0;
		DWORD answer = wide(text, rooms[index]);
		note("subst %u: %x [%S]", rooms[index], answer, text);
		answer = narrow(bytes, rooms[index]);
		note(" %x [%s]\n", answer, bytes);
	}
}
