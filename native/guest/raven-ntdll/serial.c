/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: kernel32's calls that read the settings of a serial port from text, as the MODE command writes them. */
#include "ntdll_private.h"

static BOOL skip_word(const WCHAR **text, const WCHAR *word)
{
	const WCHAR *at = *text;
	for (; *word; ++word, ++at)
		if (upper_character(*at) != *word)
			return FALSE;
	*text = at;
	return TRUE;
}

static BOOL read_count(const WCHAR **text, DWORD *value)
{
	const WCHAR *start = *text;
	ULONGLONG number = 0;
	for (; **text >= '0' && **text <= '9' && number <= MAXDWORD; ++*text)
		number = number * 10 + **text - '0';
	*value = (DWORD)number;
	return *text > start && number <= MAXDWORD;
}

static BOOL is_end(WCHAR character) { return !character || character == ' ' || character == ',' || character == '\t'; }

static BOOL read_switch(const WCHAR **text, BOOL *on)
{
	*on = skip_word(text, L"ON");
	return *on || skip_word(text, L"OFF");
}

static BOOL set_parity(WCHAR letter, DCB *settings)
{
	static const WCHAR letters[] = L"NOEMS";
	for (BYTE index = 0; letters[index]; ++index)
		if (letters[index] == upper_character(letter)) {
			settings->Parity = index;
			settings->fParity = index != NOPARITY;
			return TRUE;
		}
	return FALSE;
}

static BOOL set_stop_bits(const WCHAR **text, DCB *settings)
{
	if (skip_word(text, L"1.5"))
		settings->StopBits = ONE5STOPBITS;
	else if (skip_word(text, L"1"))
		settings->StopBits = ONESTOPBIT;
	else if (skip_word(text, L"2"))
		settings->StopBits = TWOSTOPBITS;
	else
		return FALSE;
	return TRUE;
}

/* The two digits the old form of the settings has for the higher speeds. */
static DWORD whole_speed(DWORD speed)
{
	static const DWORD speeds[][2] = {{11, 110}, {15, 150}, {30, 300}, {60, 600}, {12, 1200}, {24, 2400}, {48, 4800}, {96, 9600}, {19, 19200}};
	for (SIZE_T index = 0; index < ARRAYSIZE(speeds); ++index)
		if (speeds[index][0] == speed)
			return speeds[index][1];
	return speed;
}

/* 9600,n,8,1 with an x or a p for the flow control. */
static BOOL read_old_settings(const WCHAR *text, DCB *settings)
{
	DWORD value;
	if (!read_count(&text, &value))
		return FALSE;
	settings->BaudRate = whole_speed(value);
	settings->StopBits = settings->BaudRate == 110 ? TWOSTOPBITS : ONESTOPBIT;
	settings->ByteSize = 7;
	set_parity('E', settings);
	for (int part = 0; part < 4; ++part) {
		while (*text == ' ')
			++text;
		if (!*text)
			break;
		if (*text++ != ',')
			return FALSE;
		while (*text == ' ')
			++text;
		if (is_end(*text))
			continue;
		if (part == 0 ? !set_parity(*text++, settings) : part == 2 && !set_stop_bits(&text, settings))
			return FALSE;
		if (part == 1) {
			if (!read_count(&text, &value) || value < 5 || value > 8)
				return FALSE;
			settings->ByteSize = (BYTE)value;
		}
		if (part == 3) {
			const WCHAR flow = upper_character(*text++);
			if (flow != 'X' && flow != 'P')
				return FALSE;
			settings->fInX = settings->fOutX = flow == 'X';
			settings->fOutxCtsFlow = settings->fOutxDsrFlow = flow == 'P';
			settings->fDtrControl = flow == 'P' ? DTR_CONTROL_HANDSHAKE : DTR_CONTROL_ENABLE;
			settings->fRtsControl = flow == 'P' ? RTS_CONTROL_HANDSHAKE : RTS_CONTROL_ENABLE;
			return !*text;
		}
	}
	if (*text)
		return FALSE;
	settings->fInX = settings->fOutX = settings->fOutxCtsFlow = settings->fOutxDsrFlow = FALSE;
	settings->fDtrControl = DTR_CONTROL_ENABLE;
	settings->fRtsControl = RTS_CONTROL_ENABLE;
	return TRUE;
}

/* One name=value of the new form; what the text does not name stays as it was. */
static BOOL read_setting(const WCHAR **text, DCB *settings, COMMTIMEOUTS *timeouts)
{
	DWORD value;
	BOOL on;
	if (skip_word(text, L"BAUD=")) {
		if (!read_count(text, &value))
			return FALSE;
		settings->BaudRate = whole_speed(value);
		return TRUE;
	}
	if (skip_word(text, L"PARITY="))
		return **text && set_parity(*(*text)++, settings);
	if (skip_word(text, L"DATA=")) {
		if (!read_count(text, &value) || value < 5 || value > 8)
			return FALSE;
		settings->ByteSize = (BYTE)value;
		return TRUE;
	}
	if (skip_word(text, L"STOP="))
		return set_stop_bits(text, settings);
	if (skip_word(text, L"TO=")) {
		if (!read_switch(text, &on))
			return FALSE;
		if (timeouts) {
			ZeroMemory(timeouts, sizeof *timeouts);
			timeouts->WriteTotalTimeoutConstant = on ? 60000 : 0;
		}
		return TRUE;
	}
	if (skip_word(text, L"XON=")) {
		if (!read_switch(text, &on))
			return FALSE;
		settings->fInX = settings->fOutX = on;
		return TRUE;
	}
	if (skip_word(text, L"ODSR=")) {
		if (!read_switch(text, &on))
			return FALSE;
		settings->fOutxDsrFlow = on;
		return TRUE;
	}
	if (skip_word(text, L"OCTS=")) {
		if (!read_switch(text, &on))
			return FALSE;
		settings->fOutxCtsFlow = on;
		return TRUE;
	}
	if (skip_word(text, L"IDSR=")) {
		if (!read_switch(text, &on))
			return FALSE;
		settings->fDsrSensitivity = on;
		return TRUE;
	}
	if (skip_word(text, L"DTR=")) {
		const BOOL handshake = skip_word(text, L"HS");
		if (!handshake && !read_switch(text, &on))
			return FALSE;
		settings->fDtrControl = handshake ? DTR_CONTROL_HANDSHAKE : on ? DTR_CONTROL_ENABLE : DTR_CONTROL_DISABLE;
		return TRUE;
	}
	if (skip_word(text, L"RTS=")) {
		const BOOL handshake = skip_word(text, L"HS"), toggle = !handshake && skip_word(text, L"TG");
		if (!handshake && !toggle && !read_switch(text, &on))
			return FALSE;
		settings->fRtsControl = handshake ? RTS_CONTROL_HANDSHAKE : toggle ? RTS_CONTROL_TOGGLE : on ? RTS_CONTROL_ENABLE : RTS_CONTROL_DISABLE;
		return TRUE;
	}
	return FALSE;
}

NATIVE(BOOL) BuildCommDCBAndTimeoutsW(const WCHAR *text, DCB *settings, COMMTIMEOUTS *timeouts)
{
	DCB result = *settings;
	BOOL worked = TRUE;
	DWORD port;
	while (*text == ' ')
		++text;
	/* The device may come first, with or without a colon. */
	if (skip_word(&text, L"COM")) {
		worked = read_count(&text, &port) && port;
		while (*text == ':' || *text == ' ')
			++text;
	}
	result.DCBlength = sizeof result;
	if (worked && *text >= '0' && *text <= '9') {
		worked = read_old_settings(text, &result);
	} else {
		while (worked && *text) {
			worked = read_setting(&text, &result, timeouts) && is_end(*text);
			while (*text && is_end(*text))
				++text;
		}
	}
	if (!worked) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return FALSE;
	}
	*settings = result;
	return TRUE;
}

NATIVE(BOOL) BuildCommDCBW(const WCHAR *text, DCB *settings) { return BuildCommDCBAndTimeoutsW(text, settings, NULL); }

NATIVE(BOOL) BuildCommDCBAndTimeoutsA(const char *text, DCB *settings, COMMTIMEOUTS *timeouts)
{
	const int count = MultiByteToWideChar(CP_ACP, 0, text, -1, NULL, 0);
	WCHAR *wide = allocate((count + 1) * sizeof(WCHAR));
	if (!wide) {
		SetLastError(ERROR_NOT_ENOUGH_MEMORY);
		return FALSE;
	}
	MultiByteToWideChar(CP_ACP, 0, text, -1, wide, count);
	const BOOL worked = BuildCommDCBAndTimeoutsW(wide, settings, timeouts);
	release(wide);
	return worked;
}

NATIVE(BOOL) BuildCommDCBA(const char *text, DCB *settings) { return BuildCommDCBAndTimeoutsA(text, settings, NULL); }

/* Nothing waits in front of a character here, so the next one written is the next one sent. */
NATIVE(BOOL) TransmitCommChar(HANDLE port, char character)
{
	OVERLAPPED later = {.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL)};
	DWORD count = 0;
	BOOL worked = later.hEvent != NULL && WriteFile(port, &character, 1, &count, &later);
	if (!worked && later.hEvent && GetLastError() == ERROR_IO_PENDING)
		worked = GetOverlappedResult(port, &later, &count, TRUE);
	const DWORD error = GetLastError();
	if (later.hEvent)
		CloseHandle(later.hEvent);
	SetLastError(error);
	return worked && count == 1;
}
