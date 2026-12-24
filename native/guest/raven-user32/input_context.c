/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "input_private.h"

#define CONTEXT_MARK 0x434d4952
#define PIECE_MARK 0x434d4350

/* A block of memory of a context, behind an HIMCC. */
typedef struct {
	DWORD mark, size;
	LONG locks;
	DWORD unused;
	BYTE bytes[1];
} piece;

CRITICAL_SECTION input_lock;
BOOL host_has_input;
static context *contexts;
static DWORD input_slot;

BOOL input_start(void)
{
	InitializeCriticalSection(&input_lock);
	if ((input_slot = TlsAlloc()) == TLS_OUT_OF_INDEXES)
		return FALSE;
	host_has_input = RavenInputMethodOpen(input_translate, input_fallback);
	return TRUE;
}

thread_input *this_input(BOOL make)
{
	thread_input *self = TlsGetValue(input_slot);
	if (!self && make && (self = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *self)))
		TlsSetValue(input_slot, self);
	return self;
}

/* pieces of memory */

HIMCC WINAPI ImmCreateIMCC(DWORD size)
{
	piece *const self = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, FIELD_OFFSET(piece, bytes) + max(size, sizeof(DWORD)));
	if (!self)
		return NULL;
	self->mark = PIECE_MARK;
	self->size = size;
	return (HIMCC)self;
}

static piece *piece_of(HIMCC given)
{
	piece *const self = (piece *)given;
	return self && self->mark == PIECE_MARK ? self : NULL;
}

HIMCC WINAPI ImmDestroyIMCC(HIMCC given)
{
	piece *const self = piece_of(given);
	if (!self)
		return given;
	self->mark = 0;
	HeapFree(GetProcessHeap(), 0, self);
	return NULL;
}

LPVOID WINAPI ImmLockIMCC(HIMCC given)
{
	piece *const self = piece_of(given);
	return self ? InterlockedIncrement(&self->locks), self->bytes : NULL;
}

BOOL WINAPI ImmUnlockIMCC(HIMCC given)
{
	piece *const self = piece_of(given);
	return self && self->locks && InterlockedDecrement(&self->locks);
}

DWORD WINAPI ImmGetIMCCLockCount(HIMCC given)
{
	const piece *const self = piece_of(given);
	return self ? self->locks : 0;
}

DWORD WINAPI ImmGetIMCCSize(HIMCC given)
{
	const piece *const self = piece_of(given);
	return self ? self->size : 0;
}

HIMCC WINAPI ImmReSizeIMCC(HIMCC given, DWORD size)
{
	piece *self = piece_of(given);
	if (!self || !(self = HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, self, FIELD_OFFSET(piece, bytes) + max(size, sizeof(DWORD)))))
		return NULL;
	self->size = size;
	return (HIMCC)self;
}

/* contexts */

context *context_of(HIMC given)
{
	context *self;
	EnterCriticalSection(&input_lock);
	for (self = contexts; self && self != (context *)given; self = self->next)
		;
	LeaveCriticalSection(&input_lock);
	return self;
}

static context *new_context(DWORD default_of)
{
	context *const self = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *self);
	int index;
	if (!self)
		return NULL;
	self->mark = CONTEXT_MARK;
	self->default_of = default_of;
	self->open.open = host_has_input;
	for (index = 0; index < 4; ++index)
		self->open.candidates[index].dwIndex = (DWORD)-1;
	self->open.text = ImmCreateIMCC(sizeof(composed_text));
	self->open.candidate_lists = ImmCreateIMCC(sizeof(CANDIDATELIST));
	self->open.guide = ImmCreateIMCC(8 * sizeof(DWORD));
	self->open.own = ImmCreateIMCC(sizeof(DWORD));
	self->open.messages = ImmCreateIMCC(sizeof(made_message));
	EnterCriticalSection(&input_lock);
	self->next = contexts;
	contexts = self;
	LeaveCriticalSection(&input_lock);
	return self;
}

static void drop_context(context *self)
{
	context **link;
	EnterCriticalSection(&input_lock);
	for (link = &contexts; *link && *link != self; link = &(*link)->next)
		;
	if (*link)
		*link = self->next;
	LeaveCriticalSection(&input_lock);
	ImmDestroyIMCC(self->open.text);
	ImmDestroyIMCC(self->open.candidate_lists);
	ImmDestroyIMCC(self->open.guide);
	ImmDestroyIMCC(self->open.own);
	ImmDestroyIMCC(self->open.messages);
	HeapFree(GetProcessHeap(), 0, self);
}

static context *default_context(DWORD thread)
{
	context *self;
	EnterCriticalSection(&input_lock);
	for (self = contexts; self && self->default_of != thread; self = self->next)
		;
	if (!self)
		self = new_context(thread);
	LeaveCriticalSection(&input_lock);
	return self;
}

void input_thread_end(void)
{
	thread_input *const mine = TlsGetValue(input_slot);
	const DWORD thread = GetCurrentThreadId();
	context *self;
	EnterCriticalSection(&input_lock);
	for (self = contexts; self && self->default_of != thread; self = self->next)
		;
	LeaveCriticalSection(&input_lock);
	if (self)
		drop_context(self);
	HeapFree(GetProcessHeap(), 0, mine);
	TlsSetValue(input_slot, NULL);
}

HIMC WINAPI ImmCreateContext(void) { return (HIMC)new_context(0); }

BOOL WINAPI ImmDestroyContext(HIMC given)
{
	context *const self = context_of(given);
	if (!self || self->default_of)
		return FALSE;
	drop_context(self);
	return TRUE;
}

HIMC WINAPI ImmGetContext(HWND window)
{
	const ULONG_PTR found = window ? RavenInputContext(window, CONTEXT_ASK, 0) : 0;
	context *self;
	if (!found)
		return NULL;
	self = found == (ULONG_PTR)-1 ? default_context(GetWindowThreadProcessId(window, NULL)) : context_of((HIMC)found);
	if (self)
		self->open.window = window;
	return (HIMC)self;
}

BOOL WINAPI ImmReleaseContext(HWND window, HIMC given) { return TRUE; }

/* The window hears that its context changed, as when the focus moves. */
static void tell_change(HWND window, HIMC before, HIMC after)
{
	if (before == after || GetFocus() != window)
		return;
	if (before)
		SendMessageW(window, WM_IME_SETCONTEXT, FALSE, (LPARAM)ISC_SHOWUIALL);
	if (after)
		SendMessageW(window, WM_IME_SETCONTEXT, TRUE, (LPARAM)ISC_SHOWUIALL);
}

HIMC WINAPI ImmAssociateContext(HWND window, HIMC given)
{
	HIMC before;
	context *const self = context_of(given);
	if (!IsWindow(window) || (given && !self))
		return NULL;
	before = ImmGetContext(window);
	RavenInputContext(window, self && self->default_of == GetWindowThreadProcessId(window, NULL) ? CONTEXT_DEFAULT : CONTEXT_SET, (ULONG_PTR)given);
	tell_change(window, before, given);
	return before;
}

typedef struct {
	HIMC given;
	DWORD flags;
} association;

static BOOL CALLBACK associate_one(HWND window, LPARAM value)
{
	const association *const wanted = (const association *)value;
	const HIMC before = ImmGetContext(window);
	if (wanted->flags & IACE_DEFAULT) {
		RavenInputContext(window, CONTEXT_DEFAULT, 0);
		tell_change(window, before, ImmGetContext(window));
	} else if (before || !(wanted->flags & IACE_IGNORENOCONTEXT)) {
		ImmAssociateContext(window, wanted->given);
	}
	return TRUE;
}

BOOL WINAPI ImmAssociateContextEx(HWND window, HIMC given, DWORD flags)
{
	const association wanted = {given, flags};
	if (!IsWindow(window) || (flags & ~(DWORD)(IACE_CHILDREN | IACE_DEFAULT | IACE_IGNORENOCONTEXT)) || (given && !context_of(given) && !(flags & IACE_DEFAULT)))
		return FALSE;
	if (flags & IACE_CHILDREN)
		return EnumChildWindows(window, associate_one, (LPARAM)&wanted);
	return associate_one(window, (LPARAM)&wanted);
}

BOOL WINAPI ImmEnumInputContext(DWORD thread, IMCENUMPROC visit, LPARAM value)
{
	const context *self;
	if (!visit)
		return FALSE;
	if (!thread)
		thread = GetCurrentThreadId();
	for (self = contexts; self; self = self->next)
		if ((!self->default_of || self->default_of == thread) && !visit((HIMC)self, value))
			return FALSE;
	return TRUE;
}

/* Input methods stay off for the thread, or for the whole process. */
BOOL WINAPI ImmDisableIME(DWORD thread) { return RavenInputContext(NULL, CONTEXT_DISABLE_THREAD, thread) != 0; }

BOOL WINAPI ImmDisableLegacyIME(void) { return TRUE; }

BOOL WINAPI ImmDisableTextFrameService(DWORD thread) { return TRUE; }

LPVOID WINAPI ImmLockIMC(HIMC given)
{
	context *const self = context_of(given);
	return self ? InterlockedIncrement(&self->locks), &self->open : NULL;
}

BOOL WINAPI ImmUnlockIMC(HIMC given)
{
	context *const self = context_of(given);
	return self && self->locks && InterlockedDecrement(&self->locks);
}

DWORD WINAPI ImmGetIMCLockCount(HIMC given)
{
	const context *const self = context_of(given);
	return self ? self->locks : 0;
}

/* how a context stands */

void notify_context(context *self, WPARAM what, LPARAM value)
{
	if (IsWindow(self->open.window))
		SendMessageW(self->open.window, WM_IME_NOTIFY, what, value);
}

BOOL WINAPI ImmGetOpenStatus(HIMC given)
{
	const context *const self = context_of(given);
	return self && self->open.open;
}

BOOL WINAPI ImmSetOpenStatus(HIMC given, BOOL open)
{
	context *const self = context_of(given);
	if (!self)
		return FALSE;
	if (!self->open.open == !open)
		return TRUE;
	if (!open && self->composing)
		end_text(self, TRUE);
	self->open.open = open != 0;
	/* A closed input method gets no keys: the host's lets go of the windows of this context. */
	RavenInputContext(NULL, open ? CONTEXT_OPEN : CONTEXT_CLOSE, self->default_of ? self->default_of : (ULONG_PTR)self);
	notify_context(self, IMN_SETOPENSTATUS, 0);
	return TRUE;
}

BOOL WINAPI ImmGetConversionStatus(HIMC given, LPDWORD conversion, LPDWORD sentence)
{
	const context *const self = context_of(given);
	if (!self)
		return FALSE;
	if (conversion)
		*conversion = self->open.conversion;
	if (sentence)
		*sentence = self->open.sentence;
	return TRUE;
}

BOOL WINAPI ImmSetConversionStatus(HIMC given, DWORD conversion, DWORD sentence)
{
	context *const self = context_of(given);
	const BOOL other = self && self->open.conversion != conversion, others = self && self->open.sentence != sentence;
	if (!self)
		return FALSE;
	self->open.conversion = conversion;
	self->open.sentence = sentence;
	if (other)
		notify_context(self, IMN_SETCONVERSIONMODE, 0);
	if (others)
		notify_context(self, IMN_SETSENTENCEMODE, 0);
	return TRUE;
}

BOOL WINAPI ImmGetStatusWindowPos(HIMC given, LPPOINT place)
{
	const context *const self = context_of(given);
	if (!self || !place)
		return FALSE;
	*place = self->open.status;
	return TRUE;
}

BOOL WINAPI ImmSetStatusWindowPos(HIMC given, LPPOINT place)
{
	context *const self = context_of(given);
	if (!self || !place)
		return FALSE;
	self->open.status = *place;
	notify_context(self, IMN_SETSTATUSWINDOWPOS, 0);
	return TRUE;
}

/* where it composes */

static LONG line_height(const context *self)
{
	const LONG height = self->has_font ? self->open.font.lfHeight : 0;
	return height ? (height < 0 ? -height : height) : 16;
}

BOOL WINAPI ImmGetCompositionWindow(HIMC given, LPCOMPOSITIONFORM form)
{
	const context *const self = context_of(given);
	if (!self || !form)
		return FALSE;
	*form = self->open.form;
	return TRUE;
}

BOOL WINAPI ImmSetCompositionWindow(HIMC given, LPCOMPOSITIONFORM form)
{
	context *const self = context_of(given);
	if (!self || !form)
		return FALSE;
	self->open.form = *form;
	if (IsWindow(self->open.window)) {
		if (form->dwStyle & (CFS_POINT | CFS_FORCE_POSITION | CFS_RECT)) {
			const RECT area = {form->ptCurrentPos.x, form->ptCurrentPos.y, form->ptCurrentPos.x + 1, form->ptCurrentPos.y + line_height(self)};
			RavenInputPlace(self->open.window, &area);
		} else {
			RavenInputPlace(self->open.window, NULL);
		}
	}
	place_preview(self);
	notify_context(self, IMN_SETCOMPOSITIONWINDOW, 0);
	return TRUE;
}

BOOL WINAPI ImmGetCandidateWindow(HIMC given, DWORD index, LPCANDIDATEFORM form)
{
	const context *const self = context_of(given);
	if (!self || !form || index >= 4 || self->open.candidates[index].dwIndex == (DWORD)-1)
		return FALSE;
	*form = self->open.candidates[index];
	return TRUE;
}

BOOL WINAPI ImmSetCandidateWindow(HIMC given, LPCANDIDATEFORM form)
{
	context *const self = context_of(given);
	if (!self || !form || form->dwIndex >= 4)
		return FALSE;
	self->open.candidates[form->dwIndex] = *form;
	if (IsWindow(self->open.window) && !form->dwIndex) {
		const RECT point = {form->ptCurrentPos.x, form->ptCurrentPos.y, form->ptCurrentPos.x + 1, form->ptCurrentPos.y + 1};
		if (form->dwStyle & CFS_EXCLUDE)
			RavenInputPlace(self->open.window, &form->rcArea);
		else if (form->dwStyle & CFS_CANDIDATEPOS)
			RavenInputPlace(self->open.window, &point);
	}
	notify_context(self, IMN_SETCANDIDATEPOS, (LPARAM)1 << form->dwIndex);
	return TRUE;
}

BOOL WINAPI ImmGetCompositionFontW(HIMC given, LPLOGFONTW font)
{
	const context *const self = context_of(given);
	if (!self || !font || !self->has_font)
		return FALSE;
	*font = self->open.font;
	return TRUE;
}

BOOL WINAPI ImmSetCompositionFontW(HIMC given, LPLOGFONTW font)
{
	context *const self = context_of(given);
	if (!self || !font)
		return FALSE;
	self->open.font = *font;
	self->has_font = TRUE;
	place_preview(self);
	notify_context(self, IMN_SETCOMPOSITIONFONT, 0);
	return TRUE;
}

BOOL WINAPI ImmGetCompositionFontA(HIMC given, LPLOGFONTA font)
{
	LOGFONTW wide;
	if (!font || !ImmGetCompositionFontW(given, &wide))
		return FALSE;
	CopyMemory(font, &wide, FIELD_OFFSET(LOGFONTA, lfFaceName));
	WideCharToMultiByte(CP_ACP, 0, wide.lfFaceName, -1, font->lfFaceName, LF_FACESIZE, NULL, NULL);
	return TRUE;
}

BOOL WINAPI ImmSetCompositionFontA(HIMC given, LPLOGFONTA font)
{
	LOGFONTW wide;
	if (!font)
		return FALSE;
	CopyMemory(&wide, font, FIELD_OFFSET(LOGFONTA, lfFaceName));
	MultiByteToWideChar(CP_ACP, 0, font->lfFaceName, -1, wide.lfFaceName, LF_FACESIZE);
	return ImmSetCompositionFontW(given, &wide);
}
