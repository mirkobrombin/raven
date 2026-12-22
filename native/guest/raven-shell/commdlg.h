/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: what the common dialogs of comdlg32.dll share, apart from the file dialog. */
#pragma once

#include <windows.h>
#include <commdlg.h>
#include <cderr.h>
#include <dlgs.h>

#define ALLOC(size) HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size)
#define FREE(block) HeapFree(GetProcessHeap(), 0, block)

/* What CommDlgExtendedError answers on this thread: 0 after a dialog that was shown, cancelled or not. */
void set_dialog_error(DWORD error);
BOOL dialog_failure(DWORD error);

/* A dialog template made in memory: the frame, then its controls in dialog units. */
typedef struct Template {
	WORD words[2048];
	WORD *at;
	WORD *count;
} Template;

enum { CLASS_BUTTON = 0x80, CLASS_EDIT, CLASS_STATIC, CLASS_LISTBOX, CLASS_SCROLLBAR, CLASS_COMBOBOX };

void template_begin(Template *made, const WCHAR *title, short width, short height);
void template_item(Template *made, WORD class_atom, const WCHAR *text, WORD id, DWORD style, short x, short y, short width, short height);

/* The template a program brings for a dialog of ours: by name in its module, or as the memory it loaded; NULL with the dialog error set. */
const DLGTEMPLATE *program_template(HINSTANCE module, const void *name, BOOL by_name, BOOL wide);

typedef UINT_PTR(CALLBACK *Hook)(HWND, UINT, WPARAM, LPARAM);

/* Tells the owner that the dialog's Help button was pressed. */
void ask_help(HWND dialog, HWND owner, void *request);

/* A copy of a string in the other character set, NULL for NULL or no memory. The list forms end at an empty string. */
WCHAR *wide_copy(const char *text);
WCHAR *wide_list(const char *text);
void narrow_into(char *out, int capacity, const WCHAR *text);
