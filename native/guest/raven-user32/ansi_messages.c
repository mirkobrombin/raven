/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Messages that carry text, taken from one kind of characters to the other on their way between a sender and a window procedure. */
#include "ansi_messages.h"

/* A text made for a call, on the stack when it is short. */
struct text {
	void *heap;
	WCHAR room[128];
};

static void *text_room(struct text *text, SIZE_T bytes)
{
	text->heap = NULL;
	if (bytes <= sizeof text->room)
		return text->room;
	return text->heap = HeapAlloc(GetProcessHeap(), 0, bytes);
}

static void text_done(struct text *text)
{
	if (text->heap)
		HeapFree(GetProcessHeap(), 0, text->heap);
}

/* A title may be a resource's number after a mark, which is not text. */
static const WCHAR *widen(struct text *text, const char *from)
{
	text->heap = NULL;
	if ((ULONG_PTR)from < 0x10000)
		return (const WCHAR *)from;
	if ((BYTE)from[0] == 0xff && from[1]) {
		text->room[0] = 0xffff;
		text->room[1] = MAKEWORD(from[1], from[2]);
		text->room[2] = 0;
		return text->room;
	}
	const int count = MultiByteToWideChar(CP_ACP, 0, from, -1, NULL, 0);
	WCHAR *const to = text_room(text, count * sizeof *to);
	if (to)
		MultiByteToWideChar(CP_ACP, 0, from, -1, to, count);
	return to;
}

static const char *narrow(struct text *text, const WCHAR *from)
{
	text->heap = NULL;
	if ((ULONG_PTR)from < 0x10000)
		return (const char *)from;
	if (from[0] == 0xffff) {
		char *const mark = (char *)text->room;
		mark[0] = (char)0xff;
		mark[1] = LOBYTE(from[1]);
		mark[2] = HIBYTE(from[1]);
		mark[3] = 0;
		return mark;
	}
	const int count = WideCharToMultiByte(CP_ACP, 0, from, -1, NULL, 0, NULL, NULL);
	char *const to = text_room(text, count);
	if (to)
		WideCharToMultiByte(CP_ACP, 0, from, -1, to, count, NULL, NULL);
	return to;
}

/* ---- characters ---- */

static BOOL is_character(UINT message)
{
	switch (message) {
	case WM_CHAR:
	case WM_DEADCHAR:
	case WM_SYSCHAR:
	case WM_SYSDEADCHAR:
	case WM_IME_CHAR:
	case WM_MENUCHAR:
	case WM_CHARTOITEM:
	case EM_SETPASSWORDCHAR:
		return TRUE;
	}
	return FALSE;
}

/* The low word is one character or two narrow ones; what a message keeps above it stays. */
static WPARAM wide_character(WPARAM given)
{
	const char bytes[2] = {LOBYTE(given), HIBYTE(given)};
	WCHAR characters[2] = {0, 0};
	if (!bytes[1]) {
		if (!bytes[0])
			return given;
		MultiByteToWideChar(CP_ACP, 0, bytes, 1, characters, 2);
		return (given & ~(WPARAM)0xffff) | characters[0];
	}
	if (IsDBCSLeadByte(bytes[0])) {
		MultiByteToWideChar(CP_ACP, 0, bytes, 2, characters, 2);
		return characters[0];
	}
	MultiByteToWideChar(CP_ACP, 0, bytes, 1, &characters[0], 1);
	MultiByteToWideChar(CP_ACP, 0, bytes + 1, 1, &characters[1], 1);
	return characters[0] | (WPARAM)characters[1] << 16;
}

static WPARAM narrow_character(WPARAM given)
{
	const WCHAR character = LOWORD(given);
	BYTE bytes[4] = {0};
	if (!character)
		return given;
	WideCharToMultiByte(CP_ACP, 0, &character, 1, (char *)bytes, sizeof bytes, NULL, NULL);
	return (given & ~(WPARAM)0xffff) | MAKEWORD(bytes[0], bytes[1]);
}

WPARAM ansi_wide_word(UINT message, WPARAM given) { return is_character(message) ? wide_character(given) : given; }
WPARAM ansi_narrow_word(UINT message, WPARAM given) { return is_character(message) ? narrow_character(given) : given; }

/* A posted character is a single one. */
WPARAM ansi_posted_word(UINT message, WPARAM given)
{
	return !is_character(message) ? given : message == WM_MENUCHAR || message == WM_CHARTOITEM ? wide_character(given) : wide_character(LOBYTE(given));
}

/* ---- which messages carry text ---- */

enum carried { NOTHING, CHARACTER, GIVEN_TEXT, CREATION, DOCUMENT, FETCHED_TEXT, FETCHED_NAME, FETCHED_LINE, TEXT_LENGTH, ITEM_TEXT, ITEM_FETCHED, ITEM_LENGTH };

static enum carried carried_by(UINT message)
{
	switch (message) {
	case WM_SETTEXT:
	case WM_SETTINGCHANGE:
	case WM_DEVMODECHANGE:
	case EM_REPLACESEL:
	case CB_DIR:
	case LB_DIR:
	case LB_ADDFILE:
		return GIVEN_TEXT;
	case WM_NCCREATE:
	case WM_CREATE:
		return CREATION;
	case WM_MDICREATE:
		return DOCUMENT;
	case WM_GETTEXT:
		return FETCHED_TEXT;
	case WM_ASKCBFORMATNAME:
		return FETCHED_NAME;
	case EM_GETLINE:
		return FETCHED_LINE;
	case WM_GETTEXTLENGTH:
		return TEXT_LENGTH;
	case CB_ADDSTRING:
	case CB_INSERTSTRING:
	case CB_FINDSTRING:
	case CB_FINDSTRINGEXACT:
	case CB_SELECTSTRING:
	case LB_ADDSTRING:
	case LB_INSERTSTRING:
	case LB_FINDSTRING:
	case LB_FINDSTRINGEXACT:
	case LB_SELECTSTRING:
		return ITEM_TEXT;
	case CB_GETLBTEXT:
	case LB_GETTEXT:
		return ITEM_FETCHED;
	case CB_GETLBTEXTLEN:
	case LB_GETTEXTLEN:
		return ITEM_LENGTH;
	}
	return is_character(message) ? CHARACTER : NOTHING;
}

/* A list whose owner draws it keeps numbers in place of texts unless it says otherwise. */
static BOOL holds_texts(HWND window, UINT message)
{
	const DWORD style = GetWindowLongW(window, GWL_STYLE);
	if (message >= LB_ADDSTRING)
		return !(style & (LBS_OWNERDRAWFIXED | LBS_OWNERDRAWVARIABLE)) || style & LBS_HASSTRINGS;
	return !(style & (CBS_OWNERDRAWFIXED | CBS_OWNERDRAWVARIABLE)) || style & CBS_HASSTRINGS;
}

static enum carried carried_to(HWND window, UINT message)
{
	const enum carried kind = carried_by(message);
	return kind >= ITEM_TEXT && !holds_texts(window, message) ? NOTHING : kind;
}

BOOL ansi_carries_text(UINT message) { return carried_by(message) != NOTHING; }

BOOL ansi_carries_pointer(UINT message)
{
	const enum carried kind = carried_by(message);
	return kind != NOTHING && kind != CHARACTER && kind != TEXT_LENGTH && kind != ITEM_LENGTH;
}

/* ---- messages on their way ---- */

/* A narrow function's message to a narrow procedure arrives as it was sent, however many wide hands it goes through: what it became on the way
 * is kept here until the procedure takes it. */
static struct ansi_passage *passages;
static SRWLOCK passage_lock = SRWLOCK_INIT;

void ansi_passage_begin(struct ansi_passage *passage)
{
	passage->taken = FALSE;
	AcquireSRWLockExclusive(&passage_lock);
	passage->next = passages;
	passages = passage;
	ReleaseSRWLockExclusive(&passage_lock);
}

BOOL ansi_passage_end(struct ansi_passage *passage)
{
	AcquireSRWLockExclusive(&passage_lock);
	struct ansi_passage **at = &passages;
	while (*at != passage)
		at = &(*at)->next;
	*at = passage->next;
	ReleaseSRWLockExclusive(&passage_lock);
	return passage->taken;
}

static BOOL take_passage(HWND window, UINT message, WPARAM *wide, LPARAM *lengthy)
{
	BOOL found = FALSE;
	if (!passages)
		return FALSE;
	AcquireSRWLockExclusive(&passage_lock);
	for (struct ansi_passage *at = passages; at && !found; at = at->next)
		if (!at->taken && at->window == window && at->message == message && at->sent_wide == *wide && at->sent_lengthy == *lengthy) {
			at->taken = found = TRUE;
			*wide = at->wide;
			*lengthy = at->lengthy;
		}
	ReleaseSRWLockExclusive(&passage_lock);
	return found;
}

/* ---- the procedure's answer ---- */

/* A dialog procedure says only whether it handled the message; its answer is among the dialog's words. */
static LRESULT ask(const struct ansi_way *way, HWND window, UINT message, WPARAM wide, LPARAM lengthy, BOOL *handled)
{
	const LRESULT answer = way->pass(way, window, message, wide, lengthy);
	*handled = !way->dialog || answer;
	return way->dialog && answer ? GetWindowLongPtrW(window, DWLP_MSGRESULT) : answer;
}

static LRESULT reply(const struct ansi_way *way, HWND window, LRESULT answer)
{
	if (!way->dialog)
		return answer;
	SetWindowLongPtrW(window, DWLP_MSGRESULT, answer);
	return TRUE;
}

/* Rooms no text will ever fill need no buffer of their size. */
static SIZE_T room_of(WPARAM asked)
{
	return asked > 1 << 24 ? 1 << 24 : asked;
}

/* Puts a wide text of a length into a narrow room, with its end when there is a place for it, and tells its narrow length. */
static LRESULT store_narrow(char *to, SIZE_T room, const WCHAR *from, SIZE_T held, LRESULT length)
{
	struct text text;
	const int count = (int)min((SIZE_T)length, held);
	const int size = count ? WideCharToMultiByte(CP_ACP, 0, from, count, NULL, 0, NULL, NULL) : 0;
	char *const made = text_room(&text, size + 1);
	if (!made)
		return 0;
	if (count)
		WideCharToMultiByte(CP_ACP, 0, from, count, made, size, NULL, NULL);
	made[size] = 0;
	if (room)
		CopyMemory(to, made, min((SIZE_T)size + 1, room));
	text_done(&text);
	return count < length ? length : size;
}

static LRESULT store_wide(WCHAR *to, SIZE_T room, const char *from, SIZE_T held, LRESULT length)
{
	struct text text;
	const int size = (int)min((SIZE_T)length, held);
	const int count = size ? MultiByteToWideChar(CP_ACP, 0, from, size, NULL, 0) : 0;
	WCHAR *const made = text_room(&text, (count + 1) * sizeof *made);
	if (!made)
		return 0;
	if (size)
		MultiByteToWideChar(CP_ACP, 0, from, size, made, count);
	made[count] = 0;
	if (room)
		CopyMemory(to, made, min((SIZE_T)count + 1, room) * sizeof *made);
	text_done(&text);
	return count;
}

/* ---- a wide message to a narrow procedure ---- */

static LRESULT fetch_wide(const struct ansi_way *way, HWND window, UINT message, WPARAM wide, WCHAR *to, SIZE_T room, enum carried kind)
{
	struct text text;
	const SIZE_T size = kind == FETCHED_TEXT ? room * 2 : room;
	char *const from = text_room(&text, size + sizeof(WORD));
	BOOL handled;
	if (!from)
		return 0;
	from[0] = 0;
	if (kind == FETCHED_LINE)
		*(WORD *)from = (WORD)size;
	LRESULT length = ask(way, window, message, kind == FETCHED_LINE ? wide : size, (LPARAM)from, &handled);
	if (handled && length >= 0)
		length = store_wide(to, room, from, size, length);
	text_done(&text);
	return handled ? reply(way, window, length) : 0;
}

LRESULT ansi_to_narrow(const struct ansi_way *way, HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	const enum carried kind = carried_to(window, message);
	struct text first, second, third, fourth;
	LRESULT answer;
	BOOL handled;
	if (kind == NOTHING)
		return way->pass(way, window, message, wide, lengthy);
	if (take_passage(window, message, &wide, &lengthy))
		return way->pass(way, window, message, wide, lengthy);
	switch (kind) {
	case CHARACTER:
		return way->pass(way, window, message, narrow_character(wide), lengthy);
	case GIVEN_TEXT:
	case ITEM_TEXT:
		answer = way->pass(way, window, message, wide, (LPARAM)narrow(&first, (const WCHAR *)lengthy));
		text_done(&first);
		return answer;
	case CREATION: {
		CREATESTRUCTA made = *(const CREATESTRUCTA *)lengthy;
		const CREATESTRUCTW *const given = (const CREATESTRUCTW *)lengthy;
		MDICREATESTRUCTA document;
		third.heap = fourth.heap = NULL;
		made.lpszName = narrow(&first, given->lpszName);
		made.lpszClass = narrow(&second, given->lpszClass);
		if (given->dwExStyle & WS_EX_MDICHILD && given->lpCreateParams) {
			const MDICREATESTRUCTW *const asked = given->lpCreateParams;
			document = *(const MDICREATESTRUCTA *)asked;
			document.szClass = narrow(&third, asked->szClass);
			document.szTitle = narrow(&fourth, asked->szTitle);
			made.lpCreateParams = &document;
		}
		answer = way->pass(way, window, message, wide, (LPARAM)&made);
		text_done(&first);
		text_done(&second);
		text_done(&third);
		text_done(&fourth);
		return answer;
	}
	case DOCUMENT: {
		const MDICREATESTRUCTW *const given = (const MDICREATESTRUCTW *)lengthy;
		MDICREATESTRUCTA made = *(const MDICREATESTRUCTA *)lengthy;
		made.szClass = narrow(&first, given->szClass);
		made.szTitle = narrow(&second, given->szTitle);
		answer = way->pass(way, window, message, wide, (LPARAM)&made);
		text_done(&first);
		text_done(&second);
		return answer;
	}
	case FETCHED_TEXT:
	case FETCHED_NAME:
		return fetch_wide(way, window, message, wide, (WCHAR *)lengthy, lengthy ? room_of(wide) : 0, kind);
	case FETCHED_LINE:
		return fetch_wide(way, window, message, wide, (WCHAR *)lengthy, *(const WORD *)lengthy, kind);
	case TEXT_LENGTH:
	case ITEM_LENGTH: {
		answer = ask(way, window, message, wide, 0, &handled);
		if (!handled || answer <= 0)
			return handled ? reply(way, window, answer) : 0;
		const SIZE_T size = room_of(answer) + 1;
		char *const from = text_room(&first, size);
		if (!from)
			return reply(way, window, answer);
		from[0] = 0;
		const LRESULT length = kind == TEXT_LENGTH ? ask(way, window, WM_GETTEXT, size, (LPARAM)from, &handled) :
			ask(way, window, message == LB_GETTEXTLEN ? LB_GETTEXT : CB_GETLBTEXT, wide, (LPARAM)from, &handled);
		if (handled && length > 0)
			answer = MultiByteToWideChar(CP_ACP, 0, from, (int)min((SIZE_T)length, size), NULL, 0);
		text_done(&first);
		return reply(way, window, answer);
	}
	case ITEM_FETCHED: {
		answer = ansi_to_narrow(way, window, message == LB_GETTEXT ? LB_GETTEXTLEN : CB_GETLBTEXTLEN, wide, 0);
		if (way->dialog && answer)
			answer = GetWindowLongPtrW(window, DWLP_MSGRESULT);
		const SIZE_T size = answer > 0 ? room_of(answer) * 4 + 1 : 1;
		char *const from = text_room(&first, size + 64);
		if (!from)
			return reply(way, window, LB_ERR);
		from[0] = 0;
		answer = ask(way, window, message, wide, (LPARAM)from, &handled);
		if (handled && answer >= 0 && lengthy)
			answer = store_wide((WCHAR *)lengthy, (SIZE_T)answer + 1, from, size, answer);
		text_done(&first);
		return handled ? reply(way, window, answer) : 0;
	}
	default:
		return way->pass(way, window, message, wide, lengthy);
	}
}

/* ---- a narrow message to a wide procedure ---- */

/* Passes on what the message became, unless a narrow procedure at the other end takes it as it was. */
static LRESULT hand(const struct ansi_way *way, HWND window, UINT message, WPARAM wide, LPARAM lengthy, struct ansi_passage *passage, BOOL *handled)
{
	LRESULT answer;
	BOOL taken = FALSE;
	if (way->sent) {
		passage->sent_wide = wide;
		passage->sent_lengthy = lengthy;
		ansi_passage_begin(passage);
	}
	answer = ask(way, window, message, wide, lengthy, handled);
	if (way->sent)
		taken = ansi_passage_end(passage);
	if (taken)
		*handled = FALSE;
	return answer;
}

LRESULT ansi_to_wide(const struct ansi_way *way, HWND window, UINT message, WPARAM wide, LPARAM lengthy)
{
	const enum carried kind = carried_to(window, message);
	struct ansi_passage passage = {NULL, window, message, wide, lengthy};
	struct text first, second, third, fourth;
	LRESULT answer;
	BOOL handled;
	switch (kind) {
	case CHARACTER:
		return hand(way, window, message, wide_character(wide), lengthy, &passage, &handled);
	case GIVEN_TEXT:
	case ITEM_TEXT:
		answer = hand(way, window, message, wide, (LPARAM)widen(&first, (const char *)lengthy), &passage, &handled);
		text_done(&first);
		return answer;
	case CREATION: {
		const CREATESTRUCTA *const given = (const CREATESTRUCTA *)lengthy;
		CREATESTRUCTW made = *(const CREATESTRUCTW *)lengthy;
		MDICREATESTRUCTW document;
		third.heap = fourth.heap = NULL;
		made.lpszName = widen(&first, given->lpszName);
		made.lpszClass = widen(&second, given->lpszClass);
		if (given->dwExStyle & WS_EX_MDICHILD && given->lpCreateParams) {
			const MDICREATESTRUCTA *const asked = given->lpCreateParams;
			document = *(const MDICREATESTRUCTW *)asked;
			document.szClass = widen(&third, asked->szClass);
			document.szTitle = widen(&fourth, asked->szTitle);
			made.lpCreateParams = &document;
		}
		answer = hand(way, window, message, wide, (LPARAM)&made, &passage, &handled);
		text_done(&first);
		text_done(&second);
		text_done(&third);
		text_done(&fourth);
		return answer;
	}
	case DOCUMENT: {
		const MDICREATESTRUCTA *const given = (const MDICREATESTRUCTA *)lengthy;
		MDICREATESTRUCTW made = *(const MDICREATESTRUCTW *)lengthy;
		made.szClass = widen(&first, given->szClass);
		made.szTitle = widen(&second, given->szTitle);
		answer = hand(way, window, message, wide, (LPARAM)&made, &passage, &handled);
		text_done(&first);
		text_done(&second);
		return answer;
	}
	case FETCHED_TEXT:
	case FETCHED_NAME:
	case FETCHED_LINE: {
		const SIZE_T room = kind == FETCHED_LINE ? *(const WORD *)lengthy : lengthy ? room_of(wide) : 0;
		WCHAR *const from = text_room(&first, (room + 1) * sizeof *from);
		if (!from)
			return 0;
		from[0] = 0;
		if (kind == FETCHED_LINE)
			*(WORD *)from = (WORD)room;
		answer = hand(way, window, message, kind == FETCHED_LINE ? wide : room, (LPARAM)from, &passage, &handled);
		if (handled && answer >= 0)
			answer = store_narrow((char *)lengthy, room, from, room, answer);
		text_done(&first);
		return answer;
	}
	case TEXT_LENGTH:
	case ITEM_LENGTH: {
		answer = hand(way, window, message, wide, 0, &passage, &handled);
		if (!handled || answer <= 0)
			return answer;
		const SIZE_T room = room_of(answer) + 1;
		WCHAR *const from = text_room(&first, room * sizeof *from);
		if (!from)
			return answer;
		from[0] = 0;
		const LRESULT length = kind == TEXT_LENGTH ? ask(way, window, WM_GETTEXT, room, (LPARAM)from, &handled) :
			ask(way, window, message == LB_GETTEXTLEN ? LB_GETTEXT : CB_GETLBTEXT, wide, (LPARAM)from, &handled);
		if (handled && length > 0)
			answer = WideCharToMultiByte(CP_ACP, 0, from, (int)min((SIZE_T)length, room), NULL, 0, NULL, NULL);
		text_done(&first);
		return answer;
	}
	case ITEM_FETCHED: {
		const struct ansi_way plain = {way->pass, way->procedure, way->dialog, FALSE, way->options};
		answer = ansi_to_wide(&plain, window, message == LB_GETTEXT ? LB_GETTEXTLEN : CB_GETLBTEXTLEN, wide, 0);
		const SIZE_T room = answer > 0 ? room_of(answer) + 1 : 1;
		WCHAR *const from = text_room(&first, (room + 32) * sizeof *from);
		if (!from)
			return LB_ERR;
		from[0] = 0;
		answer = hand(way, window, message, wide, (LPARAM)from, &passage, &handled);
		if (handled && answer >= 0 && lengthy)
			answer = store_narrow((char *)lengthy, (SIZE_T)answer * 4 + 1, from, room, answer);
		text_done(&first);
		return answer;
	}
	default:
		return way->pass(way, window, message, wide, lengthy);
	}
}
