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

/* The edit control takes its lines with both characters; what the file had is put back on the way out. */
static WCHAR *with_returns(const WCHAR *text, DWORD size)
{
	struct Text made = {0};
	unix_lines = FALSE;
	for (DWORD index = 0; index < size; ++index)
		if (text[index] == L'\n') {
			unix_lines = !index || text[index - 1] != L'\r';
			break;
		}
	for (DWORD index = 0, start = 0; index <= size; ++index)
		if (index == size || (text[index] == L'\n' && (!index || text[index - 1] != L'\r'))) {
			text_add(&made, text + start, index - start);
			if (index < size)
				text_put(&made, L"\r\n");
			start = index + 1;
		}
	return text_take(&made);
}

static int encoding_of(const BYTE *bytes, DWORD size)
{
	if (size >= 2 && bytes[0] == 0xff && bytes[1] == 0xfe)
		return ENCODING_UTF16;
	if (size >= 2 && bytes[0] == 0xfe && bytes[1] == 0xff)
		return ENCODING_UTF16_BIG;
	if (size >= 3 && bytes[0] == 0xef && bytes[1] == 0xbb && bytes[2] == 0xbf)
		return ENCODING_UTF8_MARK;
	return !size || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)bytes, (int)size, NULL, 0) ? ENCODING_UTF8 : ENCODING_ANSI;
}

static BOOL read_document(const WCHAR *path)
{
	const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
	DWORD size, count = 0;
	WCHAR *text;
	if (file == INVALID_HANDLE_VALUE)
		return FALSE;
	BYTE *const bytes = (BYTE *)read_all(file, &size);
	CloseHandle(file);
	encoding = encoding_of(bytes, size);
	if (encoding == ENCODING_UTF16 || encoding == ENCODING_UTF16_BIG) {
		count = size / 2 - 1;
		text = allocate((count + 1) * sizeof *text);
		for (DWORD index = 0; index < count; ++index) {
			const BYTE *const at = bytes + 2 + index * 2;
			text[index] = encoding == ENCODING_UTF16 ? (WCHAR)(at[0] | at[1] << 8) : (WCHAR)(at[1] | at[0] << 8);
		}
	} else {
		const DWORD mark = encoding == ENCODING_UTF8_MARK ? 3 : 0;
		const UINT page = encoding == ENCODING_ANSI ? CP_ACP : CP_UTF8;
		if (size > mark)
			count = (DWORD)MultiByteToWideChar(page, 0, (const char *)bytes + mark, (int)(size - mark), NULL, 0);
		text = allocate((count + 1) * sizeof *text);
		MultiByteToWideChar(page, 0, (const char *)bytes + mark, (int)(size - mark), text, (int)count);
	}
	release(bytes);
	/* A character of nothing would end the text in the control. */
	for (DWORD index = 0; index < count; ++index)
		if (!text[index])
			text[index] = L' ';
	WCHAR *const shown = with_returns(text, count);
	SetWindowTextW(edit, shown);
	const BOOL dated = starts(text, L".LOG") && (count == 4 || text[4] == L'\r' || text[4] == L'\n');
	release(shown);
	release(text);
	lstrcpynW(file_name, path, MAX_PATH);
	/* A file that begins so is a diary, and gets the time at its end whenever it is opened. */
	if (dated) {
		const int end = GetWindowTextLengthW(edit);
		SendMessageW(edit, EM_SETSEL, (WPARAM)end, end);
		SendMessageW(edit, EM_REPLACESEL, TRUE, (LPARAM)L"\r\n");
		SendMessageW(window, WM_COMMAND, EDIT_TIME, 0);
		SendMessageW(edit, EM_REPLACESEL, TRUE, (LPARAM)L"\r\n");
	} else {
		SendMessageW(edit, EM_SETMODIFY, FALSE, 0);
	}
	show_title();
	show_place();
	return TRUE;
}
