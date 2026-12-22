/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the error the common dialogs leave, the templates they are made from, and their text in both character sets. */
#include "commdlg.h"

/* One more than the thread local slot, so that nought says there is none yet. */
static LONG error_slot;

static DWORD slot(void)
{
	if (!error_slot) {
		const DWORD made = TlsAlloc();
		if (InterlockedCompareExchange(&error_slot, (LONG)made + 1, 0))
			TlsFree(made);
	}
	return (DWORD)error_slot - 1;
}

void set_dialog_error(DWORD error) { TlsSetValue(slot(), (void *)(ULONG_PTR)error); }

BOOL dialog_failure(DWORD error)
{
	set_dialog_error(error);
	return FALSE;
}

DWORD WINAPI CommDlgExtendedError(void) { return (DWORD)(ULONG_PTR)TlsGetValue(slot()); }

static void put_text(Template *made, const WCHAR *text)
{
	do
		*made->at++ = *text;
	while (*text++);
}

void template_begin(Template *made, const WCHAR *title, short width, short height)
{
	DLGTEMPLATE *frame = (DLGTEMPLATE *)made->words;
	frame->style = DS_SETFONT | DS_MODALFRAME | DS_3DLOOK | WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE;
	frame->dwExtendedStyle = 0;
	frame->cdit = 0;
	frame->x = frame->y = 10;
	frame->cx = width;
	frame->cy = height;
	made->count = &frame->cdit;
	made->at = (WORD *)((BYTE *)made->words + 18);
	*made->at++ = 0; /* no menu, the dialog class */
	*made->at++ = 0;
	put_text(made, title);
	*made->at++ = 8;
	put_text(made, L"MS Shell Dlg");
}

void template_item(Template *made, WORD class_atom, const WCHAR *text, WORD id, DWORD style, short x, short y, short width, short height)
{
	/* Each control starts on a double word. */
	if ((made->at - made->words) & 1)
		*made->at++ = 0;
	DLGITEMTEMPLATE *item = (DLGITEMTEMPLATE *)made->at;
	item->style = style | WS_CHILD | WS_VISIBLE;
	item->dwExtendedStyle = 0;
	item->x = x;
	item->y = y;
	item->cx = width;
	item->cy = height;
	item->id = id;
	made->at = (WORD *)((BYTE *)made->at + 18);
	*made->at++ = 0xffff;
	*made->at++ = class_atom;
	put_text(made, text);
	*made->at++ = 0;
	++*made->count;
}

const DLGTEMPLATE *program_template(HINSTANCE module, const void *name, BOOL by_name, BOOL wide)
{
	HGLOBAL loaded = (HGLOBAL)module;
	const DLGTEMPLATE *found;
	if (by_name) {
		if (!name)
			return dialog_failure(CDERR_NOTEMPLATE), NULL;
		if (!module)
			return dialog_failure(CDERR_NOHINSTANCE), NULL;
		const HRSRC resource = wide ? FindResourceW(module, name, (LPCWSTR)RT_DIALOG) : FindResourceA(module, name, (LPCSTR)RT_DIALOG);
		if (!resource)
			return dialog_failure(CDERR_FINDRESFAILURE), NULL;
		if (!(loaded = LoadResource(module, resource)))
			return dialog_failure(CDERR_LOADRESFAILURE), NULL;
	}
	if (!(found = LockResource(loaded)))
		dialog_failure(CDERR_LOCKRESFAILURE);
	return found;
}
