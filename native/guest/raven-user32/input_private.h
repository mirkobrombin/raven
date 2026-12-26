/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#ifndef RAVEN_USER32_INPUT_H
#define RAVEN_USER32_INPUT_H

#include <windows.h>
#include <imm.h>

/* imm32.dll over the input methods of the host. The host tells what one composed (RavenInputMethodOpen, desktop/composition.cpp); the
 * contexts, what is being composed in each, the messages that programs learn it from and the default window that shows it live here. */

/* A text as a context holds it: the first dwSize bytes of the block are described by offsets into it. Lengths of texts count characters,
 * those of clauses bytes. */
typedef struct {
	DWORD size;
	DWORD read_attributes_length, read_attributes, read_clauses_length, read_clauses, read_length, read;
	DWORD attributes_length, attributes, clauses_length, clauses, text_length, text;
	DWORD cursor, delta;
	DWORD result_read_clauses_length, result_read_clauses, result_read_length, result_read;
	DWORD result_clauses_length, result_clauses, result_length, result;
	DWORD private_size, private_offset;
} composed_text;

/* INPUTCONTEXT, which ImmLockIMC gives out. */
typedef struct {
	HWND window;
	BOOL open;
	POINT status, keyboard;
	DWORD conversion, sentence;
	LOGFONTW font;
	COMPOSITIONFORM form;
	CANDIDATEFORM candidates[4];
	HIMCC text, candidate_lists, guide, own;
	DWORD message_count;
	HIMCC messages;
	DWORD initialized;
	DWORD reserved[3];
} public_context;

typedef struct context {
	public_context open;
	DWORD mark;
	struct context *next;
	/* The thread whose windows have it unless they are given another one; 0 for one a program made. */
	DWORD default_of;
	LONG locks;
	BOOL has_font, composing;
} context;

typedef struct {
	UINT message;
	WPARAM wparam;
	LPARAM lparam;
} made_message;

/* What the host's input method did, as the host lays it out: both texts follow. A cursor of SETTLE settles what is there. */
typedef struct {
	DWORD committed, preedit;
	LONG cursor_begin, cursor_end;
	WCHAR text[1];
} host_update;

#define SETTLE (-2)

typedef BOOL (WINAPI *input_service)(HWND window, const host_update *update, RECT *area);
VOID WINAPI RavenInputService(input_service given);

typedef struct {
	HWND window, preview;
	/* The window being composed for, and whether its program asked the default window not to show it. */
	HWND target;
	BOOL hidden;
} thread_input;

/* What the headers leave out. */
LPVOID WINAPI ImmLockIMC(HIMC given);
BOOL WINAPI ImmUnlockIMC(HIMC given);
DWORD WINAPI ImmGetIMCLockCount(HIMC given);
HIMCC WINAPI ImmCreateIMCC(DWORD size);
HIMCC WINAPI ImmDestroyIMCC(HIMCC given);
LPVOID WINAPI ImmLockIMCC(HIMCC given);
BOOL WINAPI ImmUnlockIMCC(HIMCC given);
DWORD WINAPI ImmGetIMCCLockCount(HIMCC given);
HIMCC WINAPI ImmReSizeIMCC(HIMCC given, DWORD size);
DWORD WINAPI ImmGetIMCCSize(HIMCC given);

__declspec(dllimport) BOOL WINAPI RavenInputMethodOpen(void *translate, void *fallback);
__declspec(dllimport) ULONG_PTR WINAPI RavenInputContext(HWND window, UINT action, ULONG_PTR value);
__declspec(dllimport) BOOL WINAPI RavenInputPlace(HWND window, const RECT *area);
__declspec(dllimport) BOOL WINAPI RavenInputRestart(void);

enum { CONTEXT_ASK, CONTEXT_SET, CONTEXT_DEFAULT, CONTEXT_DISABLE_THREAD, CONTEXT_CLOSE, CONTEXT_OPEN };

extern CRITICAL_SECTION input_lock;
extern BOOL host_has_input;

BOOL input_start(void);
void input_thread_end(void);
thread_input *this_input(BOOL make);

/* The context behind a handle, or NULL for what is none. */
context *context_of(HIMC given);
void notify_context(context *self, WPARAM what, LPARAM value);

/* Composed text, input_text.c. */
composed_text *open_text(context *self);
void close_text(context *self);
BOOL set_text(context *self, const WCHAR *result, DWORD result_length, const WCHAR *text, DWORD length, LONG begin, LONG end);
/* The messages that the change is told with, at most three. */
int change_text(context *self, const host_update *update, made_message *out);
/* Settles what is being composed, or drops it, and tells the window at once. */
void end_text(context *self, BOOL settle);

UINT WINAPI input_translate(HWND window, const host_update *update, made_message *out, UINT room);
LRESULT WINAPI input_fallback(HWND window, UINT message, WPARAM wparam, LPARAM lparam);
void place_preview(context *self);
BOOL is_input_message(UINT message);

#endif
