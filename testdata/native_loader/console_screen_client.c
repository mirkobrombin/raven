/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * A windowed program without a terminal that asks for a console: its cells, its screen buffers, its input and its control events. */
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0a00
#include <windows.h>

static HANDLE input, output;
static volatile LONG heard = -1;

static BOOL shows(HANDLE screen, SHORT column, SHORT row, const WCHAR *wanted)
{
	WCHAR text[16];
	const COORD place = {column, row};
	const DWORD length = (DWORD)lstrlenW(wanted);
	DWORD count = 0;
	return ReadConsoleOutputCharacterW(screen, text, length, place, &count) && count == length &&
		CompareStringOrdinal(text, (int)length, wanted, (int)length, FALSE) == CSTR_EQUAL;
}

static WORD colour(HANDLE screen, SHORT column, SHORT row)
{
	WORD attribute = 0xffff;
	const COORD place = {column, row};
	DWORD count = 0;
	return ReadConsoleOutputAttribute(screen, &attribute, 1, place, &count) && count == 1 ? attribute : 0xffff;
}

static int session(void)
{
	CONSOLE_SCREEN_BUFFER_INFO info;
	if (FreeConsole() || !AllocConsole())
		return 10;
	if (AllocConsole() || GetLastError() != ERROR_ACCESS_DENIED)
		return 11;
	input = GetStdHandle(STD_INPUT_HANDLE);
	output = GetStdHandle(STD_OUTPUT_HANDLE);
	if (!GetConsoleScreenBufferInfo(output, &info))
		return 12;
	return info.dwSize.X == 80 && info.dwSize.Y == 25 && !info.dwCursorPosition.X && !info.dwCursorPosition.Y ? 0 : 13;
}

static int cells(void)
{
	CHAR_INFO block[6], blank = {{L'.'}, 7};
	const COORD size = {3, 2}, origin = {0, 0}, second = {0, 1}, corner = {79, 24};
	SMALL_RECT area = {78, 5, 80, 6}, moved = {0, 0, 4, 0};
	DWORD count = 0;
	SetConsoleTextAttribute(output, 0x1e);
	if (!WriteConsoleW(output, L"Hello\r\nworld", 12, &count, NULL) || !shows(output, 0, 0, L"Hello") || !shows(output, 0, 1, L"world"))
		return 20;
	SetConsoleTextAttribute(output, 7);
	if (colour(output, 4, 1) != 0x1e || colour(output, 5, 1) != 7)
		return 21;
	for (unsigned at = 0; at < 6; ++at) {
		block[at].Char.UnicodeChar = (WCHAR)(L'a' + at);
		block[at].Attributes = (WORD)(0x40 | at);
	}
	/* The third column is off the screen, which the rectangle says when it comes back. */
	if (!WriteConsoleOutputW(output, block, size, origin, &area) || area.Right != 79 || area.Left != 78 || !shows(output, 78, 5, L"ab") ||
		!shows(output, 78, 6, L"de") || colour(output, 79, 6) != 0x44)
		return 22;
	area = (SMALL_RECT){0, 0, 1, 0};
	if (!ReadConsoleOutputW(output, block, size, second, &area) || block[0].Char.UnicodeChar != L'a' || block[3].Char.UnicodeChar != L'H' ||
		block[4].Attributes != 0x1e)
		return 23;
	if (!FillConsoleOutputAttribute(output, 0x2f, 2, second, &count) || count != 2 || colour(output, 1, 1) != 0x2f || colour(output, 2, 1) != 0x1e ||
		!shows(output, 0, 1, L"world"))
		return 24;
	/* "Hello" moves two cells right and down two rows; what it leaves is filled. */
	if (!ScrollConsoleScreenBufferW(output, &moved, NULL, (COORD){2, 2}, &blank) || !shows(output, 0, 0, L".....") || !shows(output, 2, 2, L"Hello"))
		return 25;
	SetConsoleCursorPosition(output, corner);
	if (!WriteConsoleW(output, L"x\r\n", 3, &count, NULL) || !shows(output, 79, 23, L"x") || !shows(output, 2, 1, L"Hello"))
		return 26;
	return 0;
}

static int screens(void)
{
	CONSOLE_SCREEN_BUFFER_INFO info;
	const COORD home = {0, 0};
	DWORD count = 0;
	const HANDLE other = CreateConsoleScreenBuffer(GENERIC_READ | GENERIC_WRITE, 0, NULL, CONSOLE_TEXTMODE_BUFFER, NULL);
	if (other == INVALID_HANDLE_VALUE || !GetConsoleScreenBufferInfo(other, &info) || info.dwCursorPosition.X || info.dwCursorPosition.Y)
		return 30;
	if (!WriteFile(other, "second", 6, &count, NULL) || !shows(other, 0, 0, L"second") || shows(output, 0, 0, L"second"))
		return 31;
	if (!SetConsoleActiveScreenBuffer(other) || !SetConsoleCursorPosition(output, home) || !WriteConsoleW(output, L"first", 5, &count, NULL))
		return 32;
	if (!shows(output, 0, 0, L"first") || !shows(other, 0, 0, L"second") || !SetConsoleActiveScreenBuffer(output) || !CloseHandle(other))
		return 33;
	return SetConsoleActiveScreenBuffer(other) ? 34 : 0;
}

static int typed(void)
{
	INPUT_RECORD keys[3], back[4];
	WCHAR line[16];
	DWORD count = 0;
	SecureZeroMemory(keys, sizeof keys);
	for (unsigned at = 0; at < 3; ++at) {
		keys[at].EventType = KEY_EVENT;
		keys[at].Event.KeyEvent.bKeyDown = TRUE;
		keys[at].Event.KeyEvent.wRepeatCount = 1;
		keys[at].Event.KeyEvent.uChar.UnicodeChar = L"hi\r"[at];
	}
	keys[2].Event.KeyEvent.wVirtualKeyCode = VK_RETURN;
	if (!WriteConsoleInputW(input, keys, 3, &count) || count != 3 || !GetNumberOfConsoleInputEvents(input, &count) || count != 3)
		return 40;
	if (!PeekConsoleInputW(input, back, 4, &count) || count != 3 || back[2].Event.KeyEvent.wVirtualKeyCode != VK_RETURN)
		return 41;
	if (!ReadConsoleW(input, line, 16, &count, NULL) || count != 4 || line[0] != L'h' || line[3] != L'\n')
		return 42;
	return 0;
}

static BOOL WINAPI hear(DWORD event)
{
	InterlockedExchange(&heard, (LONG)event);
	return TRUE;
}

int raven_entry(void)
{
	int failed = session();
	if (!failed)
		failed = cells();
	if (!failed)
		failed = screens();
	if (!failed)
		failed = typed();
	if (failed)
		return failed;
	if (!SetConsoleCtrlHandler(hear, TRUE) || !GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, 0))
		return 50;
	for (int wait = 0; wait < 1000 && heard < 0; ++wait)
		Sleep(10);
	if (heard != CTRL_BREAK_EVENT)
		return 51;
	return FreeConsole() && !FreeConsole() ? 0 : 52;
}
