/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven accessibility component: the words for the roles and states of accessible objects. */
#include "oleacc.h"

static const WCHAR *const roles[] = {L"unknown object", L"title bar", L"menu bar", L"scroll bar", L"grip", L"sound", L"cursor", L"caret", L"alert", L"window", L"client",
	L"popup menu", L"menu item", L"tool tip", L"application", L"document", L"pane", L"chart", L"dialog", L"border", L"grouping", L"separator", L"tool bar", L"status bar",
	L"table", L"column header", L"row header", L"column", L"row", L"cell", L"link", L"help balloon", L"character", L"list", L"list item", L"outline", L"outline item",
	L"page tab", L"property page", L"indicator", L"graphic", L"text", L"editable text", L"push button", L"check box", L"radio button", L"combo box", L"drop down",
	L"progress bar", L"dial", L"hot key field", L"slider", L"spin box", L"diagram", L"animation", L"equation", L"drop down button", L"menu button",
	L"grid drop down button", L"white space", L"page tab list", L"clock", L"split button", L"IP address", L"outline button"};

/* The word of each bit, from the lowest. */
static const WCHAR *const states[] = {L"unavailable", L"selected", L"focused", L"pressed", L"checked", L"mixed", L"read only", L"hot tracked", L"default", L"expanded",
	L"collapsed", L"busy", L"floating", L"marqueed", L"animated", L"invisible", L"offscreen", L"sizeable", L"moveable", L"self voicing", L"focusable", L"selectable", L"linked",
	L"traversed", L"multiple selectable", L"extended selectable", L"alert low", L"alert medium", L"alert high", L"protected", L"has popup"};

/* The length of the word, or what of it fits; without a buffer the length alone. */
static UINT give_wide(const WCHAR *word, WCHAR *text, UINT room)
{
	UINT length = word ? lstrlenW(word) : 0;
	if (!text)
		return length;
	if (!room)
		return 0;
	if (length >= room)
		length = room - 1;
	memcpy(text, word, length * sizeof(WCHAR));
	text[length] = 0;
	return length;
}

static UINT give_narrow(const WCHAR *word, char *text, UINT room)
{
	WCHAR part[40];
	UINT length = give_wide(word, text ? part : NULL, text && room < 40 ? room : 40);
	if (text && room) {
		for (UINT at = 0; at < length; ++at)
			text[at] = (char)part[at];
		text[length] = 0;
	}
	return length;
}

static const WCHAR *role_word(DWORD role)
{
	return role < ARRAYSIZE(roles) ? roles[role] : NULL;
}

/* Of several bits the lowest names the state. */
static const WCHAR *state_word(DWORD state)
{
	if (!state)
		return L"normal";
	for (UINT bit = 0; bit < ARRAYSIZE(states); ++bit)
		if (state & 1u << bit)
			return states[bit];
	return NULL;
}

UINT WINAPI GetRoleTextW(DWORD role, LPWSTR text, UINT room) { return give_wide(role_word(role), text, room); }

UINT WINAPI GetRoleTextA(DWORD role, LPSTR text, UINT room) { return give_narrow(role_word(role), text, room); }

UINT WINAPI GetStateTextW(DWORD state, LPWSTR text, UINT room) { return give_wide(state_word(state), text, room); }

UINT WINAPI GetStateTextA(DWORD state, LPSTR text, UINT room) { return give_narrow(state_word(state), text, room); }
