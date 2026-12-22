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
