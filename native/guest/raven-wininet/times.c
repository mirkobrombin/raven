/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "internet.h"

/* Times as HTTP writes them. */

static const WCHAR days[7][4] = {L"Sun", L"Mon", L"Tue", L"Wed", L"Thu", L"Fri", L"Sat"};
static const WCHAR months[12][4] = {L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun", L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec"};

BOOL WINAPI InternetTimeFromSystemTimeW(const SYSTEMTIME *time, DWORD format, LPWSTR buffer, DWORD size)
{
	FILETIME checked;
	if (!time || !buffer || format != INTERNET_RFC1123_FORMAT || !SystemTimeToFileTime(time, &checked) || time->wDayOfWeek > 6)
		return fail(ERROR_INVALID_PARAMETER);
	if (size < INTERNET_RFC1123_BUFSIZE * sizeof *buffer)
		return fail(ERROR_INSUFFICIENT_BUFFER);
	wsprintfW(buffer, L"%s, %02d %s %4d %02d:%02d:%02d GMT", days[time->wDayOfWeek], time->wDay, months[time->wMonth - 1], time->wYear, time->wHour,
		time->wMinute, time->wSecond);
	return TRUE;
}

BOOL WINAPI InternetTimeFromSystemTimeA(const SYSTEMTIME *time, DWORD format, LPSTR buffer, DWORD size)
{
	WCHAR wide[INTERNET_RFC1123_BUFSIZE];
	if (!buffer)
		return fail(ERROR_INVALID_PARAMETER);
	if (!InternetTimeFromSystemTimeW(time, format, wide, sizeof wide))
		return FALSE;
	if (size < INTERNET_RFC1123_BUFSIZE)
		return fail(ERROR_INSUFFICIENT_BUFFER);
	WideCharToMultiByte(CP_ACP, 0, wide, -1, buffer, size, NULL, NULL);
	return TRUE;
}

BOOL WINAPI InternetTimeFromSystemTime(const SYSTEMTIME *time, DWORD format, LPSTR buffer, DWORD size)
{
	return InternetTimeFromSystemTimeA(time, format, buffer, size);
}

static BOOL is_digit(WCHAR character) { return character >= L'0' && character <= L'9'; }
static BOOL is_letter(WCHAR character) { return (character | 32) >= L'a' && (character | 32) <= L'z'; }

/* Reads the three forms servers send ("Sun, 06 Nov 1994 08:49:37 GMT", "Sunday, 06-Nov-94 08:49:37 GMT" and "Sun Nov  6 08:49:37 1994"): the
 * month is a word, the clock has colons, the first other number is the day and the next one the year. */
static BOOL read_time(const WCHAR *text, SYSTEMTIME *time)
{
	BOOL day = FALSE, month = FALSE, year = FALSE;
	memset(time, 0, sizeof *time);
	while (*text) {
		if (is_letter(*text)) {
			for (WORD index = 0; index < 12; ++index)
				if (!month && starts_with(text, months[index])) {
					time->wMonth = index + 1;
					month = TRUE;
				}
			while (is_letter(*text))
				++text;
		} else if (is_digit(*text)) {
			const WCHAR *end = text;
			const WORD number = (WORD)read_number(text);
			while (is_digit(*end))
				++end;
			if (*end == L':') {
				time->wHour = number;
				time->wMinute = (WORD)read_number(end + 1);
				for (++end; is_digit(*end); ++end)
					;
				if (*end == L':') {
					time->wSecond = (WORD)read_number(end + 1);
					for (++end; is_digit(*end); ++end)
						;
				}
			} else if (!day) {
				time->wDay = number;
				day = TRUE;
			} else if (!year) {
				time->wYear = end - text > 2 ? number : number < 70 ? 2000 + number : 1900 + number;
				year = TRUE;
			}
			text = end;
		} else {
			++text;
		}
	}
	return day && month && year;
}

BOOL parse_time(const WCHAR *text, FILETIME *time)
{
	SYSTEMTIME parts;
	return read_time(text, &parts) && SystemTimeToFileTime(&parts, time);
}

BOOL WINAPI InternetTimeToSystemTimeW(LPCWSTR text, SYSTEMTIME *time, DWORD reserved)
{
	FILETIME moment;
	if (!text || !time)
		return fail(ERROR_INVALID_PARAMETER);
	/* A text without a time stands for the present. */
	GetSystemTime(time);
	while (*text && !is_letter(*text) && !is_digit(*text))
		++text;
	if (!*text)
		return TRUE;
	return parse_time(text, &moment) && FileTimeToSystemTime(&moment, time);
}

BOOL WINAPI InternetTimeToSystemTimeA(LPCSTR text, SYSTEMTIME *time, DWORD reserved)
{
	WCHAR *wide = widen(text);
	const BOOL result = InternetTimeToSystemTimeW(wide, time, reserved);
	give_back(wide);
	return result;
}

BOOL WINAPI InternetTimeToSystemTime(LPCSTR text, SYSTEMTIME *time, DWORD reserved)
{
	return InternetTimeToSystemTimeA(text, time, reserved);
}
