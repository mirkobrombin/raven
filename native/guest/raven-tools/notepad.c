/* notepad.exe: NOTEPAD [/A | /W] [/P | /PT] [file], which programs open their texts and scripts their notes with. The window has the class and the edit
   control scripts look for, and a file is written the way it was read: its encoding, with or without a mark, and its ends of lines. */

#include "tool.h"
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>

enum { TEXT_NEW = 1, TEXT_OPEN, TEXT_SAVE, TEXT_SAVE_AS, TEXT_PRINT, TEXT_EXIT, EDIT_UNDO = 16, EDIT_CUT, EDIT_COPY, EDIT_PASTE, EDIT_DELETE, EDIT_FIND, EDIT_NEXT,
	EDIT_REPLACE, EDIT_GO_TO, EDIT_ALL, EDIT_TIME, FORMAT_WRAP = 32, FORMAT_FONT, VIEW_STATUS = 64, HELP_ABOUT };
enum { ENCODING_ANSI, ENCODING_UTF16, ENCODING_UTF16_BIG, ENCODING_UTF8, ENCODING_UTF8_MARK };
enum { EDIT_ID = 15, STATUS_ID = 1025, LINE_ID = 100 };

static HINSTANCE module;
static HWND window, edit, status, search;
static HFONT font;
static LOGFONTW font_look;
static WCHAR file_name[MAX_PATH], sought[256], instead[256];
static FINDREPLACEW search_about;
static DWORD search_flags = FR_DOWN;
static UINT search_message;
static int encoding = ENCODING_UTF8;
static BOOL unix_lines, wrap;

static const WCHAR settings[] = L"Software\\Microsoft\\Notepad", filter[] = L"Text Documents (*.txt)\0*.txt\0All Files\0*.*\0";

static WCHAR *edited(DWORD *size)
{
	*size = (DWORD)GetWindowTextLengthW(edit);
	WCHAR *const text = allocate((*size + 1) * sizeof(WCHAR));
	*size = (DWORD)GetWindowTextW(edit, text, (int)*size + 1);
	return text;
}

static int tell(const WCHAR *before, const WCHAR *name, const WCHAR *after, UINT kind)
{
	struct Text text = {0};
	text_put(&text, before);
	text_put(&text, name);
	text_put(&text, after);
	const int answer = MessageBoxW(window, text.data, L"Notepad", kind);
	release(text.data);
	return answer;
}

static const WCHAR *last_part(const WCHAR *path)
{
	const WCHAR *found = path;
	for (; *path; ++path)
		if (*path == L'\\' || *path == L'/')
			found = path + 1;
	return found;
}

static void show_title(void)
{
	struct Text text = {0};
	if (SendMessageW(edit, EM_GETMODIFY, 0, 0))
		text_char(&text, L'*');
	text_put(&text, *file_name ? last_part(file_name) : L"Untitled");
	text_put(&text, L" - Notepad");
	SetWindowTextW(window, text.data);
	release(text.data);
}

static void show_place(void)
{
	static const WCHAR *const names[] = {L"  ANSI", L"  UTF-16 LE", L"  UTF-16 BE", L"  UTF-8", L"  UTF-8 with BOM"};
	struct Text text = {0};
	DWORD start = 0, end = 0;
	if (!status)
		return;
	SendMessageW(edit, EM_GETSEL, (WPARAM)&start, (LPARAM)&end);
	const DWORD line = (DWORD)SendMessageW(edit, EM_LINEFROMCHAR, end, 0), first = (DWORD)SendMessageW(edit, EM_LINEINDEX, line, 0);
	text_put(&text, L"  Ln ");
	put_number(&text, line + 1, FALSE);
	text_put(&text, L", Col ");
	put_number(&text, end - first + 1, FALSE);
	SendMessageW(status, SB_SETTEXTW, 0, (LPARAM)text.data);
	SendMessageW(status, SB_SETTEXTW, 1, (LPARAM)(unix_lines ? L"  Unix (LF)" : L"  Windows (CRLF)"));
	SendMessageW(status, SB_SETTEXTW, 2, (LPARAM)names[encoding]);
	release(text.data);
}

/* ---- files ---- */
