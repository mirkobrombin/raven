/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Calls of ntdll on processes, threads, sections, ports of completion and stacks, and the block of parameters a process is made with. */
#include <windows.h>
#include <winternl.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "native_objects_answers.inc"
#endif

static HMODULE ntdll;

#define NATIVE(result, name, ...) \
	static result (NTAPI *name)(__VA_ARGS__); \
	if (!name && !(name = (void *)GetProcAddress(ntdll, #name))) { \
		note("%s missing\n", #name); \
		return; \
	}

/* The start of RTL_USER_PROCESS_PARAMETERS, at the program's width. */
typedef struct {
	ULONG room, length, flags, debug;
	HANDLE console;
	ULONG console_flags;
	HANDLE input, output, error;
	UNICODE_STRING folder;
	HANDLE folder_handle;
	UNICODE_STRING libraries, image, command;
	WCHAR *environment;
	ULONG x, y, width, height, columns, rows, fill, window_flags, show;
	UNICODE_STRING title, desktop, shell, runtime;
} parameters;

static void counted(const char *what, const parameters *all, const UNICODE_STRING *text)
{
	const BYTE *place = (const BYTE *)text->Buffer;
	note(" %s %d/%d %d", what, text->Length, text->MaximumLength, place != NULL);
	if (!(all->flags & 1))
		place += place ? (ULONG_PTR)all : 0;
	note(" %d [", place >= (const BYTE *)(all + 1) && place < (const BYTE *)all + all->length);
	for (int at = 0; place && at < text->Length / 2; ++at)
		note("%c", (char)((const WCHAR *)place)[at]);
	note("]");
}

static void show(const char *when, const parameters *all)
{
	note("%s: flags %x same room %d debug %x console %d environment %d\n", when, (UINT)all->flags, all->room == all->length, (UINT)all->debug, all->console != NULL, all->environment != NULL);
	counted("folder", all, &all->folder);
	counted("libraries", all, &all->libraries);
	counted("image", all, &all->image);
	counted("command", all, &all->command);
	note("\n");
	counted("title", all, &all->title);
	counted("desktop", all, &all->desktop);
	counted("shell", all, &all->shell);
	counted("runtime", all, &all->runtime);
	note("\n");
}
