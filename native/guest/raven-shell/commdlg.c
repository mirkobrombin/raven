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

void ask_help(HWND dialog, HWND owner, void *request)
{
	const UINT message = RegisterWindowMessageW(L"commdlg_help");
	if (owner)
		SendMessageW(owner, message, (WPARAM)dialog, (LPARAM)request);
}

static WCHAR *wide_bytes(const char *text, int size)
{
	const int length = MultiByteToWideChar(CP_ACP, 0, text, size, NULL, 0);
	WCHAR *made = ALLOC((length + 1) * sizeof(WCHAR));
	if (made)
		MultiByteToWideChar(CP_ACP, 0, text, size, made, length);
	return made;
}

WCHAR *wide_copy(const char *text) { return text ? wide_bytes(text, lstrlenA(text) + 1) : NULL; }

WCHAR *wide_list(const char *text)
{
	const char *end = text;
	if (!text)
		return NULL;
	while (*end)
		end += lstrlenA(end) + 1;
	return wide_bytes(text, (int)(end - text) + 1);
}

void narrow_into(char *out, int capacity, const WCHAR *text)
{
	if (out && capacity > 0 && !WideCharToMultiByte(CP_ACP, 0, text, -1, out, capacity, NULL, NULL))
		out[capacity - 1] = 0;
}

/* ----- The file dialogs of programs that speak the code page ----- */

/* Where a character of the wide path is in the narrow one. */
static WORD narrow_offset(const WCHAR *path, WORD offset) { return (WORD)WideCharToMultiByte(CP_ACP, 0, path, offset, NULL, 0, NULL, NULL); }

/* Gives the chosen path, or the folder and the names after it, back in the code page. */
static BOOL give_files(OPENFILENAMEA *request, const OPENFILENAMEW *wide)
{
	const WCHAR *end = wide->lpstrFile;
	if (request->Flags & OFN_ALLOWMULTISELECT)
		while (*end)
			end += lstrlenW(end) + 1;
	else
		end += lstrlenW(end);
	const int length = (int)(end - wide->lpstrFile) + 1, needed = WideCharToMultiByte(CP_ACP, 0, wide->lpstrFile, length, NULL, 0, NULL, NULL);
	if (!request->lpstrFile || (DWORD)needed > request->nMaxFile) {
		if (request->lpstrFile && request->nMaxFile >= 2)
			*(WORD *)request->lpstrFile = (WORD)needed;
		return dialog_failure(FNERR_BUFFERTOOSMALL);
	}
	WideCharToMultiByte(CP_ACP, 0, wide->lpstrFile, length, request->lpstrFile, needed, NULL, NULL);
	request->nFileOffset = narrow_offset(wide->lpstrFile, wide->nFileOffset);
	request->nFileExtension = wide->nFileExtension ? narrow_offset(wide->lpstrFile, wide->nFileExtension) : 0;
	if (request->lpstrFileTitle && request->nMaxFileTitle)
		narrow_into(request->lpstrFileTitle, (int)request->nMaxFileTitle, wide->lpstrFile + wide->nFileOffset);
	return TRUE;
}

static BOOL ansi_dialog(OPENFILENAMEA *request, BOOL(WINAPI *show)(OPENFILENAMEW *))
{
	OPENFILENAMEW wide;
	if (!request || (request->lStructSize != sizeof *request && request->lStructSize != OPENFILENAME_SIZE_VERSION_400A))
		return dialog_failure(CDERR_STRUCTSIZE);
	ZeroMemory(&wide, sizeof wide);
	/* Both forms have the same fields; the strings are what differs. */
	CopyMemory(&wide, request, request->lStructSize);
	wide.lStructSize = sizeof wide;
	wide.nMaxFile = request->nMaxFile > 4096 ? request->nMaxFile : 4096;
	WCHAR *const texts[] = {wide_list(request->lpstrFilter), wide_copy(request->lpstrInitialDir), wide_copy(request->lpstrTitle),
		wide_copy(request->lpstrDefExt), ALLOC(wide.nMaxFile * sizeof(WCHAR))};
	wide.lpstrFilter = texts[0];
	wide.lpstrInitialDir = texts[1];
	wide.lpstrTitle = texts[2];
	wide.lpstrDefExt = texts[3];
	wide.lpstrFile = texts[4];
	wide.lpstrCustomFilter = NULL;
	wide.lpstrFileTitle = NULL;
	BOOL shown = FALSE;
	if (!wide.lpstrFile) {
		dialog_failure(CDERR_MEMALLOCFAILURE);
	} else {
		if (request->lpstrFile)
			MultiByteToWideChar(CP_ACP, 0, request->lpstrFile, -1, wide.lpstrFile, (int)wide.nMaxFile - 1);
		shown = show(&wide) && give_files(request, &wide);
		request->nFilterIndex = wide.nFilterIndex;
	}
	for (int index = 0; index < 5; ++index)
		if (texts[index])
			FREE(texts[index]);
	return shown;
}

BOOL WINAPI GetOpenFileNameA(LPOPENFILENAMEA request) { return ansi_dialog(request, GetOpenFileNameW); }
BOOL WINAPI GetSaveFileNameA(LPOPENFILENAMEA request) { return ansi_dialog(request, GetSaveFileNameW); }

/* The size asked for counts bytes, as does the answer of a buffer that is too small. */
short WINAPI GetFileTitleA(LPCSTR file, LPSTR title, WORD size)
{
	WCHAR *path = wide_copy(file), name[MAX_PATH];
	const short failed = path ? GetFileTitleW(path, name, MAX_PATH) : -1;
	if (path)
		FREE(path);
	if (failed)
		return failed > 0 ? -1 : failed;
	const int needed = WideCharToMultiByte(CP_ACP, 0, name, -1, NULL, 0, NULL, NULL);
	if (!title || needed > size)
		return (short)needed;
	WideCharToMultiByte(CP_ACP, 0, name, -1, title, size, NULL, NULL);
	return 0;
}
