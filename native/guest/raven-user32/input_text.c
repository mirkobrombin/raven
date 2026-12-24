/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "input_private.h"

#define ATTRIBUTE_INPUT 0
#define ATTRIBUTE_TARGET_CONVERTED 1
#define ATTRIBUTE_CONVERTED 2
#define NO_DATA (-1)
#define GENERAL_ERROR (-2)

composed_text *open_text(context *self) { return ImmLockIMCC(self->open.text); }

void close_text(context *self) { ImmUnlockIMCC(self->open.text); }

/* The bounds of the clauses: the part the cursor covers is one of its own. */
static DWORD find_clauses(DWORD *out, DWORD length, DWORD begin, DWORD end)
{
	DWORD count = 0;
	out[count++] = 0;
	if (begin && begin < length)
		out[count++] = begin;
	if (end > begin && end < length)
		out[count++] = end;
	if (length)
		out[count++] = length;
	return count * sizeof *out;
}

BOOL set_text(context *self, const WCHAR *result, DWORD result_length, const WCHAR *text, DWORD length, LONG begin, LONG end)
{
	const BOOL marked = begin >= 0 && end > begin && (DWORD)end <= length;
	const DWORD at = begin < 0 || (DWORD)begin > length ? length : (DWORD)begin;
	/* The clauses first, which are aligned, then the texts and the attributes. */
	const DWORD size = sizeof(composed_text) + 6 * sizeof(DWORD) + (result_length + 1 + length + 1) * sizeof(WCHAR) + length;
	const HIMCC grown = ImmReSizeIMCC(self->open.text, size);
	composed_text *made;
	BYTE *base;
	DWORD index;
	if (!grown)
		return FALSE;
	self->open.text = grown;
	made = open_text(self);
	base = (BYTE *)made;
	ZeroMemory(made, size);
	made->size = size;
	made->clauses = sizeof *made;
	made->clauses_length = length ? find_clauses((DWORD *)(base + made->clauses), length, marked ? begin : 0, marked ? end : 0) : 0;
	made->result_clauses = made->clauses + 4 * sizeof(DWORD);
	made->result_clauses_length = result_length ? find_clauses((DWORD *)(base + made->result_clauses), result_length, 0, 0) : 0;
	made->text = made->result_clauses + 2 * sizeof(DWORD);
	made->text_length = length;
	CopyMemory(base + made->text, text, length * sizeof(WCHAR));
	made->result = made->text + (length + 1) * sizeof(WCHAR);
	made->result_length = result_length;
	CopyMemory(base + made->result, result, result_length * sizeof(WCHAR));
	made->attributes = made->result + (result_length + 1) * sizeof(WCHAR);
	made->attributes_length = length;
	for (index = 0; index < length; ++index)
		base[made->attributes + index] = !marked ? ATTRIBUTE_INPUT :
			index >= (DWORD)begin && index < (DWORD)end ? ATTRIBUTE_TARGET_CONVERTED : ATTRIBUTE_CONVERTED;
	made->cursor = at;
	close_text(self);
	return TRUE;
}

int change_text(context *self, const host_update *update, made_message *out)
{
	const WCHAR *committed = update->text, *text = update->text + update->committed;
	DWORD committed_length = update->committed, length = update->preedit;
	WCHAR *kept = NULL;
	int count = 0;
	if (update->cursor_begin == SETTLE) {
		const composed_text *const now = open_text(self);
		if (self->composing && (kept = HeapAlloc(GetProcessHeap(), 0, (now->text_length + 1) * sizeof(WCHAR)))) {
			CopyMemory(kept, (const BYTE *)now + now->text, now->text_length * sizeof(WCHAR));
			committed = kept;
			committed_length = now->text_length;
		}
		close_text(self);
	}
	if ((!self->composing && !committed_length && !length) || !set_text(self, committed, committed_length, text, length, update->cursor_begin, update->cursor_end)) {
		HeapFree(GetProcessHeap(), 0, kept);
		return 0;
	}
	if (!self->composing) {
		self->composing = TRUE;
		out[count++] = (made_message){WM_IME_STARTCOMPOSITION, 0, 0};
	}
	/* Without any flag the text was given up. */
	out[count++] = (made_message){WM_IME_COMPOSITION, length ? text[length - 1] : committed_length ? committed[committed_length - 1] : 0,
		(committed_length ? GCS_RESULTSTR | GCS_RESULTCLAUSE : 0) |
			(length ? GCS_COMPSTR | GCS_COMPATTR | GCS_COMPCLAUSE | GCS_CURSORPOS | GCS_DELTASTART : 0)};
	if (!length) {
		self->composing = FALSE;
		out[count++] = (made_message){WM_IME_ENDCOMPOSITION, 0, 0};
	}
	HeapFree(GetProcessHeap(), 0, kept);
	return count;
}

static void send_made(const context *self, const made_message *made, int count)
{
	const HWND window = self->open.window;
	int index;
	for (index = 0; index < count && IsWindow(window); ++index)
		SendMessageW(window, made[index].message, made[index].wparam, made[index].lparam);
}

void end_text(context *self, BOOL settle)
{
	const host_update update = {0, 0, settle ? SETTLE : -1, -1};
	made_message made[3];
	RavenInputRestart();
	if (self->composing)
		send_made(self, made, change_text(self, &update, made));
}

/* reading it */

/* How many bytes of the code page the first characters of a text are. */
static DWORD bytes_of(const WCHAR *text, DWORD count) { return count ? WideCharToMultiByte(CP_ACP, 0, text, count, NULL, 0, NULL, NULL) : 0; }

/* What a text is asked for under one of its indices: where it is and how long, and the text that it goes with. */
static BOOL find_part(const composed_text *from, DWORD index, const void **at, DWORD *size, const WCHAR **text, DWORD *length)
{
	const BYTE *const base = (const BYTE *)from;
	const BOOL result = (index & (GCS_RESULTREADSTR | GCS_RESULTREADCLAUSE | GCS_RESULTSTR | GCS_RESULTCLAUSE)) != 0;
	*text = (const WCHAR *)(base + (result ? from->result : from->text));
	*length = result ? from->result_length : from->text_length;
	*at = NULL;
	*size = 0;
	switch (index) {
	case GCS_COMPSTR: case GCS_RESULTSTR: *at = *text; *size = *length * sizeof(WCHAR); return TRUE;
	case GCS_COMPATTR: *at = base + from->attributes; *size = from->attributes_length; return TRUE;
	case GCS_COMPCLAUSE: *at = base + from->clauses; *size = from->clauses_length; return TRUE;
	case GCS_RESULTCLAUSE: *at = base + from->result_clauses; *size = from->result_clauses_length; return TRUE;
	/* The host does not say how a text is read. */
	case GCS_COMPREADSTR: case GCS_COMPREADATTR: case GCS_COMPREADCLAUSE: case GCS_RESULTREADSTR: case GCS_RESULTREADCLAUSE: return TRUE;
	}
	return FALSE;
}

static LONG hand_out(const void *from, DWORD size, void *out, DWORD room)
{
	if (!out || !room)
		return size;
	size = min(size, room);
	CopyMemory(out, from, size);
	return size;
}

static LONG hand_narrow(DWORD index, const void *from, DWORD size, const WCHAR *text, DWORD length, void *out, DWORD room)
{
	const DWORD whole = index & (GCS_COMPCLAUSE | GCS_RESULTCLAUSE) ? size : bytes_of(text, length);
	BYTE *const made = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, whole + sizeof(DWORD));
	DWORD at, written = 0;
	LONG result;
	if (!made)
		return GENERAL_ERROR;
	if (index & (GCS_COMPSTR | GCS_RESULTSTR)) {
		WideCharToMultiByte(CP_ACP, 0, text, length, (char *)made, whole, NULL, NULL);
	} else if (index == GCS_COMPATTR) {
		/* Each byte of a character has its attribute. */
		for (at = 0; at < length; ++at)
			for (; written < bytes_of(text, at + 1); ++written)
				made[written] = ((const BYTE *)from)[at];
	} else {
		for (at = 0; at < size / sizeof(DWORD); ++at)
			((DWORD *)made)[at] = bytes_of(text, ((const DWORD *)from)[at]);
	}
	result = hand_out(made, size || length ? whole : 0, out, room);
	HeapFree(GetProcessHeap(), 0, made);
	return result;
}

static LONG get_text(HIMC given, DWORD index, void *out, DWORD room, BOOL wide)
{
	context *const self = context_of(given);
	const composed_text *from;
	const void *at;
	const WCHAR *text;
	DWORD size, length;
	LONG result;
	if (!self)
		return NO_DATA;
	from = open_text(self);
	if (index == GCS_CURSORPOS || index == GCS_DELTASTART) {
		const DWORD place = index == GCS_CURSORPOS ? from->cursor : from->delta;
		result = wide ? place : bytes_of((const WCHAR *)((const BYTE *)from + from->text), place);
	} else if (!find_part(from, index, &at, &size, &text, &length)) {
		result = GENERAL_ERROR;
	} else if (wide || !size) {
		result = hand_out(at, size, out, room);
	} else {
		result = hand_narrow(index, at, size, text, length, out, room);
	}
	close_text(self);
	return result;
}

LONG WINAPI ImmGetCompositionStringW(HIMC given, DWORD index, LPVOID out, DWORD room) { return get_text(given, index, out, room, TRUE); }

LONG WINAPI ImmGetCompositionStringA(HIMC given, DWORD index, LPVOID out, DWORD room) { return get_text(given, index, out, room, FALSE); }

/* a program composing by itself */

BOOL WINAPI ImmSetCompositionStringW(HIMC given, DWORD index, LPVOID text, DWORD size, LPVOID reading, DWORD reading_size)
{
	context *const self = context_of(given);
	const DWORD length = text ? size / sizeof(WCHAR) : 0;
	host_update *update;
	made_message made[3];
	if (!self || (index != SCS_SETSTR && index != GCS_COMPSTR) || !(update = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *update + size)))
		return FALSE;
	update->preedit = length;
	update->cursor_begin = update->cursor_end = length;
	CopyMemory(update->text, text, length * sizeof(WCHAR));
	send_made(self, made, change_text(self, update, made));
	HeapFree(GetProcessHeap(), 0, update);
	return TRUE;
}

BOOL WINAPI ImmSetCompositionStringA(HIMC given, DWORD index, LPVOID text, DWORD size, LPVOID reading, DWORD reading_size)
{
	const DWORD length = text && size ? MultiByteToWideChar(CP_ACP, 0, text, size, NULL, 0) : 0;
	WCHAR *const wide = HeapAlloc(GetProcessHeap(), 0, (length + 1) * sizeof(WCHAR));
	BOOL result;
	if (!wide)
		return FALSE;
	if (length)
		MultiByteToWideChar(CP_ACP, 0, text, size, wide, length);
	result = ImmSetCompositionStringW(given, index, wide, length * sizeof(WCHAR), NULL, 0);
	HeapFree(GetProcessHeap(), 0, wide);
	return result;
}

BOOL WINAPI ImmNotifyIME(HIMC given, DWORD action, DWORD index, DWORD value)
{
	context *const self = context_of(given);
	/* The host shows its candidates by itself. */
	if (!self || action != NI_COMPOSITIONSTR)
		return FALSE;
	if (index == CPS_COMPLETE || index == CPS_CANCEL)
		end_text(self, index == CPS_COMPLETE);
	else if (index != CPS_CONVERT && index != CPS_REVERT)
		return FALSE;
	return TRUE;
}
