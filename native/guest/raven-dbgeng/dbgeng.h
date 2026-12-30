/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#pragma once

#define WIN32_LEAN_AND_MEAN
#include <stddef.h>
#include <windows.h>
#include <objbase.h>
#include <dbghelp.h>
#include <dbgeng.h>

/* An interface of a client: the methods first, as COM wants, then the client it is part of. */
typedef struct face {
	const void *const *methods;
	struct client *of;
} face;

enum { CLIENT, CONTROL, SYMBOLS, DATA, SYSTEM, FACES };

typedef struct client {
	face faces[FACES];
	LONG references;
	ULONG output_mask;
	IDebugOutputCallbacks *output;
	IDebugEventCallbacks *events;
} client;

/* The process looked at, one for all clients. It is attached first and there for them once the engine has waited for its event. */
typedef struct target {
	HANDLE process;
	DWORD id;
	BOOL ready, held;
} target;

extern target looked_at;
/* How many clients there are: the process is let go with the last. */
extern LONG clients;

extern const void *const client_methods[], *const control_methods[], *const symbol_methods[], *const data_methods[], *const system_methods[];

#define METHOD HRESULT STDMETHODCALLTYPE

/* engine.c */
HRESULT STDMETHODCALLTYPE face_query(face *this, REFIID iid, void **out);
ULONG STDMETHODCALLTYPE face_keep(face *this);
ULONG STDMETHODCALLTYPE face_drop(face *this);
HRESULT last_failure(void);
/* Hands out a text and its length with the closing zero: S_FALSE when the buffer holds only its beginning. */
HRESULT give_text(const char *text, char *buffer, ULONG size, ULONG *needed);

/* A method the engine does not have fails with E_NOTIMPL. A 32-bit callee takes its arguments off the stack, so there is one for each
 * number of words, the interface included; 0 is for the methods that take any number, whose caller cleans up. */
#define LACKING(words) HRESULT lacking_##words(void)
LACKING(0); LACKING(1); LACKING(2); LACKING(3); LACKING(4); LACKING(5); LACKING(6); LACKING(7); LACKING(8); LACKING(9); LACKING(10); LACKING(11);
LACKING(13);
#define NONE(name, words) (const void *)lacking_##words
#define FACE_METHODS (const void *)face_query, (const void *)face_keep, (const void *)face_drop
