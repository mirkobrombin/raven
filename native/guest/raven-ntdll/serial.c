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
