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

static BOOL write_document(const WCHAR *path)
{
	static const BYTE marks[][3] = {{0}, {0xff, 0xfe}, {0xfe, 0xff}, {0}, {0xef, 0xbb, 0xbf}};
	static const DWORD mark_sizes[] = {0, 2, 2, 0, 3};
	DWORD size, kept = 0, bytes, done = 0;
	WCHAR *const text = edited(&size);
	BYTE *out;
	for (DWORD index = 0; index < size; ++index)
		if (!unix_lines || text[index] != L'\r' || text[index + 1] != L'\n')
			text[kept++] = text[index];
	if (encoding == ENCODING_UTF16 || encoding == ENCODING_UTF16_BIG) {
		bytes = kept * 2;
		out = allocate(bytes);
		for (DWORD index = 0; index < kept; ++index) {
			out[index * 2 + (encoding == ENCODING_UTF16_BIG)] = (BYTE)text[index];
			out[index * 2 + (encoding == ENCODING_UTF16)] = (BYTE)(text[index] >> 8);
		}
	} else {
		BOOL lost = FALSE;
		/* What the old encoding cannot say is not thrown away. */
		if (encoding == ENCODING_ANSI && kept && (WideCharToMultiByte(CP_ACP, 0, text, (int)kept, NULL, 0, NULL, &lost), lost))
			encoding = ENCODING_UTF8;
		const UINT page = encoding == ENCODING_ANSI ? CP_ACP : CP_UTF8;
		bytes = kept ? (DWORD)WideCharToMultiByte(page, 0, text, (int)kept, NULL, 0, NULL, NULL) : 0;
		out = allocate(bytes);
		WideCharToMultiByte(page, 0, text, (int)kept, (char *)out, (int)bytes, NULL, NULL);
	}
	release(text);
	const HANDLE file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	BOOL written = file != INVALID_HANDLE_VALUE;
	if (written) {
		written = (!mark_sizes[encoding] || WriteFile(file, marks[encoding], mark_sizes[encoding], &done, NULL)) && (!bytes || WriteFile(file, out, bytes, &done, NULL)) &&
			SetEndOfFile(file);
		CloseHandle(file);
	}
	release(out);
	if (!written) {
		tell(L"Cannot save the file ", path, L".\r\n\r\nMake sure that the path and the file name are correct.", MB_ICONEXCLAMATION);
		return FALSE;
	}
	if (path != file_name)
		lstrcpynW(file_name, path, MAX_PATH);
	SendMessageW(edit, EM_SETMODIFY, FALSE, 0);
	show_title();
	show_place();
	return TRUE;
}

static BOOL ask_name(WCHAR *path, BOOL to_save)
{
	OPENFILENAMEW about = {sizeof about};
	about.hwndOwner = window;
	about.lpstrFilter = filter;
	about.lpstrFile = path;
	about.nMaxFile = MAX_PATH;
	about.lpstrDefExt = L"txt";
	about.Flags = OFN_HIDEREADONLY | OFN_PATHMUSTEXIST | (to_save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
	return to_save ? GetSaveFileNameW(&about) : GetOpenFileNameW(&about);
}

static BOOL save_document(BOOL ask)
{
	WCHAR path[MAX_PATH] = L"*.txt";
	if (*file_name && !ask)
		return write_document(file_name);
	if (*file_name)
		lstrcpyW(path, file_name);
	return ask_name(path, TRUE) && write_document(path);
}

/* What was changed and not kept is asked about before it goes. */
static BOOL may_go(void)
{
	if (!SendMessageW(edit, EM_GETMODIFY, 0, 0) || (!*file_name && !GetWindowTextLengthW(edit)))
		return TRUE;
	const int answer = tell(L"Do you want to save changes to ", *file_name ? file_name : L"Untitled", L"?", MB_YESNOCANCEL | MB_ICONQUESTION);
	return answer == IDNO || (answer == IDYES && save_document(FALSE));
}

static void open_or_make(const WCHAR *path)
{
	if (read_document(path))
		return;
	if (GetLastError() == ERROR_FILE_NOT_FOUND) {
		if (tell(L"Cannot find the ", path, L" file.\r\n\r\nDo you want to create a new file?", MB_YESNOCANCEL | MB_ICONEXCLAMATION) == IDYES) {
			SetWindowTextW(edit, L"");
			encoding = ENCODING_UTF8;
			unix_lines = FALSE;
			write_document(path);
		}
		return;
	}
	tell(L"Cannot open the file ", path, L".", MB_ICONEXCLAMATION);
}

/* ---- printing ---- */

static void print_document(BOOL ask, const WCHAR *printer)
{
	PRINTDLGW about = {sizeof about};
	DOCINFOW job = {sizeof job};
	TEXTMETRICW metrics;
	DWORD size, at = 0;
	HDC paper = printer ? CreateDCW(L"WINSPOOL", printer, NULL, NULL) : NULL;
	if (!paper) {
		about.hwndOwner = window;
		about.Flags = PD_RETURNDC | PD_NOPAGENUMS | PD_NOSELECTION | (ask ? 0 : PD_RETURNDEFAULT);
		if (!PrintDlgW(&about) || !(paper = about.hDC))
			return;
	}
	LOGFONTW look = font_look;
	look.lfHeight = MulDiv(font_look.lfHeight, GetDeviceCaps(paper, LOGPIXELSY), 96);
	const HFONT own = CreateFontIndirectW(&look), before = SelectObject(paper, own);
	GetTextMetricsW(paper, &metrics);
	const int dots_x = GetDeviceCaps(paper, LOGPIXELSX), dots_y = GetDeviceCaps(paper, LOGPIXELSY), width = GetDeviceCaps(paper, HORZRES) - dots_x * 3 / 2,
		bottom = GetDeviceCaps(paper, VERTRES) - dots_y, height = metrics.tmHeight + metrics.tmExternalLeading;
	WCHAR *const text = edited(&size);
	job.lpszDocName = *file_name ? last_part(file_name) : L"Untitled";
	if (StartDocW(paper, &job) > 0) {
		int y = bottom + 1;
		BOOL page = FALSE;
		while (at < size) {
			DWORD line = 0;
			int fits = 0;
			SIZE extent;
			while (at + line < size && text[at + line] != L'\r' && text[at + line] != L'\n')
				++line;
			if (y + height > bottom) {
				if (page)
					EndPage(paper);
				if (StartPage(paper) <= 0)
					break;
				SelectObject(paper, own);
				page = TRUE;
				y = dots_y;
			}
			if (line && GetTextExtentExPointW(paper, text + at, (int)line, width, &fits, NULL, &extent) && fits && (DWORD)fits < line)
				line = (DWORD)fits;
			TabbedTextOutW(paper, dots_x * 3 / 4, y, text + at, (int)line, 0, NULL, dots_x * 3 / 4);
			y += height;
			at += line;
			if (at < size && text[at] == L'\r')
				++at;
			if (at < size && text[at] == L'\n')
				++at;
		}
		if (page)
			EndPage(paper);
		EndDoc(paper);
	}
	release(text);
	DeleteObject(SelectObject(paper, before));
	DeleteDC(paper);
}

/* ---- searching ---- */

static BOOL is_word(WCHAR character) { return IsCharAlphaNumericW(character) || character == L'_'; }

static BOOL stands(const WCHAR *text, DWORD size, DWORD at, DWORD wanted)
{
	if (at + wanted > size || CompareStringW(LOCALE_USER_DEFAULT, search_flags & FR_MATCHCASE ? 0 : NORM_IGNORECASE, text + at, (int)wanted, sought, (int)wanted) != CSTR_EQUAL)
		return FALSE;
	return !(search_flags & FR_WHOLEWORD) || ((!at || !is_word(text[at - 1])) && (at + wanted == size || !is_word(text[at + wanted])));
}

static BOOL find_next(BOOL speak)
{
	const DWORD wanted = length(sought);
	DWORD size, start = 0, end = 0, at;
	BOOL found = FALSE;
	WCHAR *const text = edited(&size);
	SendMessageW(edit, EM_GETSEL, (WPARAM)&start, (LPARAM)&end);
	if (search_flags & FR_DOWN) {
		for (at = end; wanted && !found && at + wanted <= size; ++at)
			found = stands(text, size, at, wanted);
		--at;
	} else {
		for (at = start; wanted && !found && at--;)
			found = stands(text, size, at, wanted);
		at += !found;
	}
	release(text);
	if (found) {
		SendMessageW(edit, EM_SETSEL, at, at + wanted);
		SendMessageW(edit, EM_SCROLLCARET, 0, 0);
	} else if (speak) {
		tell(L"Cannot find \"", sought, L"\"", MB_ICONINFORMATION);
	}
	return found;
}

static BOOL selection_is_sought(void)
{
	DWORD size, start = 0, end = 0;
	WCHAR *const text = edited(&size);
	SendMessageW(edit, EM_GETSEL, (WPARAM)&start, (LPARAM)&end);
	const BOOL is = end - start == length(sought) && stands(text, size, start, end - start);
	release(text);
	return is;
}

static void ask_search(BOOL replace)
{
	if (search)
		return;
	search_about.lStructSize = sizeof search_about;
	search_about.hwndOwner = window;
	search_about.lpstrFindWhat = sought;
	search_about.wFindWhatLen = sizeof sought;
	search_about.lpstrReplaceWith = instead;
	search_about.wReplaceWithLen = sizeof instead;
	search_about.Flags = search_flags & (FR_DOWN | FR_MATCHCASE | FR_WHOLEWORD);
	search = replace ? ReplaceTextW(&search_about) : FindTextW(&search_about);
}

static void on_search(const FINDREPLACEW *asked)
{
	if (asked->Flags & FR_DIALOGTERM) {
		search = NULL;
		return;
	}
	search_flags = asked->Flags;
	if (asked->Flags & FR_REPLACEALL) {
		search_flags |= FR_DOWN;
		SendMessageW(edit, EM_SETSEL, 0, 0);
		while (find_next(FALSE))
			SendMessageW(edit, EM_REPLACESEL, TRUE, (LPARAM)instead);
		SendMessageW(edit, EM_SETSEL, 0, 0);
	} else {
		if (asked->Flags & FR_REPLACE) {
			search_flags |= FR_DOWN;
			if (selection_is_sought())
				SendMessageW(edit, EM_REPLACESEL, TRUE, (LPARAM)instead);
		}
		find_next(TRUE);
	}
}

/* ---- the question for a line ---- */

static INT_PTR CALLBACK line_proc(HWND dialog, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message == WM_INITDIALOG) {
		SetDlgItemInt(dialog, LINE_ID, (UINT)SendMessageW(edit, EM_LINEFROMCHAR, (WPARAM)-1, 0) + 1, FALSE);
		SendDlgItemMessageW(dialog, LINE_ID, EM_SETSEL, 0, -1);
		SetFocus(GetDlgItem(dialog, LINE_ID));
		return FALSE;
	}
	if (message == WM_COMMAND && LOWORD(wparam) == IDOK) {
		const UINT line = GetDlgItemInt(dialog, LINE_ID, NULL, FALSE);
		const int at = line ? (int)SendMessageW(edit, EM_LINEINDEX, line - 1, 0) : -1;
		if (at < 0) {
			MessageBoxW(dialog, L"The line number is beyond the total number of lines", L"Notepad - Goto Line", MB_OK);
			return TRUE;
		}
		SendMessageW(edit, EM_SETSEL, (WPARAM)at, at);
		SendMessageW(edit, EM_SCROLLCARET, 0, 0);
		EndDialog(dialog, 1);
		return TRUE;
	}
	if (message == WM_COMMAND && LOWORD(wparam) == IDCANCEL)
		return EndDialog(dialog, 0);
	return FALSE;
}

static WORD *put_item(WORD *at, DWORD style, short x, short y, short width, short height, WORD id, WORD kind, const WCHAR *text)
{
	at = (WORD *)(((ULONG_PTR)at + 3) & ~(ULONG_PTR)3);
	DLGITEMTEMPLATE *const item = (DLGITEMTEMPLATE *)at;
	const DLGITEMTEMPLATE made = {style | WS_CHILD | WS_VISIBLE, 0, x, y, width, height, id};
	*item = made;
	at = (WORD *)(item + 1);
	*at++ = 0xffff;
	*at++ = kind;
	while ((*at++ = *text++))
		;
	*at++ = 0;
	return at;
}
