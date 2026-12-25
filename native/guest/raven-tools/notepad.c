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

static void ask_line(void)
{
	static const WCHAR title[] = L"Go To Line", face[] = L"MS Shell Dlg";
	DWORD room[128] = {0};
	DLGTEMPLATE *const about = (DLGTEMPLATE *)room;
	WORD *at = (WORD *)(about + 1);
	about->style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_SETFONT | DS_CENTER;
	about->cdit = 4;
	about->cx = 150;
	about->cy = 56;
	at += 2;
	for (DWORD index = 0; index < sizeof title / sizeof title[0]; ++index)
		*at++ = title[index];
	*at++ = 8;
	for (DWORD index = 0; index < sizeof face / sizeof face[0]; ++index)
		*at++ = face[index];
	at = put_item(at, 0, 7, 7, 80, 9, 0xffff, 0x82, L"&Line number:");
	at = put_item(at, WS_BORDER | WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL, 7, 17, 136, 12, LINE_ID, 0x81, L"");
	at = put_item(at, WS_TABSTOP | BS_DEFPUSHBUTTON, 39, 36, 50, 14, IDOK, 0x80, L"Go To");
	put_item(at, WS_TABSTOP, 93, 36, 50, 14, IDCANCEL, 0x80, L"Cancel");
	DialogBoxIndirectParamW(module, about, window, line_proc, 0);
}

/* ---- the window ---- */

static void place_children(void)
{
	RECT area, bar = {0};
	GetClientRect(window, &area);
	if (status) {
		SendMessageW(status, WM_SIZE, 0, 0);
		GetWindowRect(status, &bar);
		const int parts[] = {area.right - 260, area.right - 130, -1};
		SendMessageW(status, SB_SETPARTS, 3, (LPARAM)parts);
		show_place();
	}
	MoveWindow(edit, 0, 0, area.right, area.bottom - (bar.bottom - bar.top), TRUE);
}

/* Whether lines are broken is settled as the control is made. */
static void make_edit(void)
{
	const HWND old = edit;
	const DWORD style = WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_NOHIDESEL | (wrap ? 0 : WS_HSCROLL | ES_AUTOHSCROLL);
	DWORD size = 0;
	WCHAR *const text = old ? edited(&size) : NULL;
	const BOOL changed = old && SendMessageW(old, EM_GETMODIFY, 0, 0);
	edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"Edit", NULL, style, 0, 0, 0, 0, window, (HMENU)(INT_PTR)EDIT_ID, module, NULL);
	SendMessageW(edit, EM_SETLIMITTEXT, 0x7ffffffe, 0);
	SendMessageW(edit, WM_SETFONT, (WPARAM)font, FALSE);
	if (old) {
		SetWindowTextW(edit, text);
		SendMessageW(edit, EM_SETMODIFY, changed, 0);
		release(text);
		DestroyWindow(old);
		SetFocus(edit);
	}
	place_children();
}

static void make_status(BOOL shown)
{
	if (shown && !status)
		status = CreateWindowExW(0, STATUSCLASSNAMEW, NULL, WS_CHILD | WS_VISIBLE | SBARS_SIZEGRIP, 0, 0, 0, 0, window, (HMENU)(INT_PTR)STATUS_ID, module, NULL);
	else if (!shown && status) {
		DestroyWindow(status);
		status = NULL;
	}
	place_children();
}

static HMENU make_menu(void)
{
	static const struct {
		const WCHAR *title;
		struct {
			UINT id;
			const WCHAR *text;
		} items[14];
	} menus[] = {{L"&File", {{TEXT_NEW, L"&New\tCtrl+N"}, {TEXT_OPEN, L"&Open...\tCtrl+O"}, {TEXT_SAVE, L"&Save\tCtrl+S"}, {TEXT_SAVE_AS, L"Save &As...\tCtrl+Shift+S"}, {0, L""},
			{TEXT_PRINT, L"&Print...\tCtrl+P"}, {0, L""}, {TEXT_EXIT, L"E&xit"}}},
		{L"&Edit", {{EDIT_UNDO, L"&Undo\tCtrl+Z"}, {0, L""}, {EDIT_CUT, L"Cu&t\tCtrl+X"}, {EDIT_COPY, L"&Copy\tCtrl+C"}, {EDIT_PASTE, L"&Paste\tCtrl+V"}, {EDIT_DELETE, L"De&lete\tDel"},
			{0, L""}, {EDIT_FIND, L"&Find...\tCtrl+F"}, {EDIT_NEXT, L"Find &Next\tF3"}, {EDIT_REPLACE, L"&Replace...\tCtrl+H"}, {EDIT_GO_TO, L"&Go To...\tCtrl+G"},
			{EDIT_ALL, L"Select &All\tCtrl+A"}, {EDIT_TIME, L"Time/&Date\tF5"}}},
		{L"F&ormat", {{FORMAT_WRAP, L"&Word Wrap"}, {FORMAT_FONT, L"&Font..."}}}, {L"&View", {{VIEW_STATUS, L"&Status Bar"}}}, {L"&Help", {{HELP_ABOUT, L"&About Notepad"}}}};
	const HMENU bar = CreateMenu();
	for (DWORD menu = 0; menu < sizeof menus / sizeof menus[0]; ++menu) {
		const HMENU popup = CreatePopupMenu();
		for (DWORD item = 0; item < 14 && menus[menu].items[item].text; ++item)
			AppendMenuW(popup, menus[menu].items[item].id ? MF_STRING : MF_SEPARATOR, menus[menu].items[item].id, menus[menu].items[item].text);
		AppendMenuW(bar, MF_POPUP, (UINT_PTR)popup, menus[menu].title);
	}
	return bar;
}

static void prepare_menu(HMENU menu)
{
	DWORD start = 0, end = 0;
	SendMessageW(edit, EM_GETSEL, (WPARAM)&start, (LPARAM)&end);
	const UINT chosen = start != end ? MF_ENABLED : MF_GRAYED;
	EnableMenuItem(menu, EDIT_UNDO, SendMessageW(edit, EM_CANUNDO, 0, 0) ? MF_ENABLED : MF_GRAYED);
	EnableMenuItem(menu, EDIT_CUT, chosen);
	EnableMenuItem(menu, EDIT_COPY, chosen);
	EnableMenuItem(menu, EDIT_DELETE, chosen);
	EnableMenuItem(menu, EDIT_PASTE, IsClipboardFormatAvailable(CF_UNICODETEXT) ? MF_ENABLED : MF_GRAYED);
	EnableMenuItem(menu, EDIT_GO_TO, wrap ? MF_GRAYED : MF_ENABLED);
	CheckMenuItem(menu, FORMAT_WRAP, wrap ? MF_CHECKED : MF_UNCHECKED);
	CheckMenuItem(menu, VIEW_STATUS, status ? MF_CHECKED : MF_UNCHECKED);
}

static void choose_font(void)
{
	CHOOSEFONTW about = {sizeof about};
	LOGFONTW look = font_look;
	about.hwndOwner = window;
	about.lpLogFont = &look;
	about.Flags = CF_SCREENFONTS | CF_INITTOLOGFONTSTRUCT | CF_NOVERTFONTS;
	if (!ChooseFontW(&about))
		return;
	const HFONT old = font;
	font_look = look;
	font = CreateFontIndirectW(&look);
	SendMessageW(edit, WM_SETFONT, (WPARAM)font, TRUE);
	DeleteObject(old);
}

static void on_command(UINT command)
{
	WCHAR path[MAX_PATH] = L"";
	switch (command) {
	case TEXT_NEW:
		if (may_go()) {
			*file_name = 0;
			encoding = ENCODING_UTF8;
			unix_lines = FALSE;
			SetWindowTextW(edit, L"");
			SendMessageW(edit, EM_SETMODIFY, FALSE, 0);
			show_title();
			show_place();
		}
		break;
	case TEXT_OPEN:
		if (may_go() && ask_name(path, FALSE))
			open_or_make(path);
		break;
	case TEXT_SAVE: save_document(FALSE); break;
	case TEXT_SAVE_AS: save_document(TRUE); break;
	case TEXT_PRINT: print_document(TRUE, NULL); break;
	case TEXT_EXIT: SendMessageW(window, WM_CLOSE, 0, 0); break;
	case EDIT_UNDO: SendMessageW(edit, EM_UNDO, 0, 0); break;
	case EDIT_CUT: SendMessageW(edit, WM_CUT, 0, 0); break;
	case EDIT_COPY: SendMessageW(edit, WM_COPY, 0, 0); break;
	case EDIT_PASTE: SendMessageW(edit, WM_PASTE, 0, 0); break;
	case EDIT_DELETE: SendMessageW(edit, WM_CLEAR, 0, 0); break;
	case EDIT_FIND: ask_search(FALSE); break;
	case EDIT_REPLACE: ask_search(TRUE); break;
	case EDIT_NEXT:
		if (*sought)
			find_next(TRUE);
		else
			ask_search(FALSE);
		break;
	case EDIT_GO_TO:
		if (!wrap)
			ask_line();
		break;
	case EDIT_ALL: SendMessageW(edit, EM_SETSEL, 0, -1); break;
	case EDIT_TIME: {
		WCHAR now[128];
		GetTimeFormatW(LOCALE_USER_DEFAULT, TIME_NOSECONDS, NULL, NULL, now, 60);
		lstrcatW(now, L" ");
		GetDateFormatW(LOCALE_USER_DEFAULT, DATE_SHORTDATE, NULL, NULL, now + length(now), 60);
		SendMessageW(edit, EM_REPLACESEL, TRUE, (LPARAM)now);
		break;
	}
	case FORMAT_WRAP:
		wrap = !wrap;
		make_edit();
		break;
	case FORMAT_FONT: choose_font(); break;
	case VIEW_STATUS: make_status(!status); break;
	case HELP_ABOUT: ShellAboutW(window, L"Notepad", L"Raven's editor of plain texts.", NULL); break;
	}
}

static void keep_settings(void)
{
	HKEY key;
	const DWORD wrapped = wrap, bar = status != NULL;
	if (RegCreateKeyExW(HKEY_CURRENT_USER, settings, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL))
		return;
	RegSetValueExW(key, L"fWrap", 0, REG_DWORD, (const BYTE *)&wrapped, sizeof wrapped);
	RegSetValueExW(key, L"StatusBar", 0, REG_DWORD, (const BYTE *)&bar, sizeof bar);
	RegSetValueExW(key, L"lfFaceName", 0, REG_SZ, (const BYTE *)font_look.lfFaceName, (length(font_look.lfFaceName) + 1) * sizeof(WCHAR));
	RegSetValueExW(key, L"lfHeight", 0, REG_DWORD, (const BYTE *)&font_look.lfHeight, sizeof(DWORD));
	RegCloseKey(key);
}

static LRESULT CALLBACK window_proc(HWND self, UINT message, WPARAM wparam, LPARAM lparam)
{
	if (message == search_message && search_message) {
		on_search((const FINDREPLACEW *)lparam);
		return 0;
	}
	switch (message) {
	case WM_CREATE:
		window = self;
		make_edit();
		DragAcceptFiles(self, TRUE);
		return 0;
	case WM_SIZE: place_children(); return 0;
	case WM_SETFOCUS: SetFocus(edit); return 0;
	case WM_INITMENU: prepare_menu((HMENU)wparam); return 0;
	case WM_COMMAND:
		if (LOWORD(wparam) != EDIT_ID)
			on_command(LOWORD(wparam));
		else if (HIWORD(wparam) == EN_CHANGE)
			show_title();
		else if (HIWORD(wparam) == EN_ERRSPACE)
			MessageBoxW(self, L"There is not enough memory for this text.", L"Notepad", MB_ICONEXCLAMATION);
		return 0;
	case WM_DROPFILES: {
		WCHAR path[MAX_PATH];
		if (DragQueryFileW((HDROP)wparam, 0, path, MAX_PATH) && may_go())
			open_or_make(path);
		DragFinish((HDROP)wparam);
		return 0;
	}
	case WM_QUERYENDSESSION: return may_go();
	case WM_CLOSE:
		if (may_go()) {
			keep_settings();
			DestroyWindow(self);
		}
		return 0;
	case WM_DESTROY: PostQuitMessage(0); return 0;
	}
	return DefWindowProcW(self, message, wparam, lparam);
}

/* The keys the menu names; the control has those of the clipboard itself. */
static UINT command_of(const MSG *message)
{
	static const struct {
		WORD key;
		BOOL control, shift;
		UINT command;
	} keys[] = {{'N', TRUE, FALSE, TEXT_NEW}, {'O', TRUE, FALSE, TEXT_OPEN}, {'S', TRUE, FALSE, TEXT_SAVE}, {'S', TRUE, TRUE, TEXT_SAVE_AS}, {'P', TRUE, FALSE, TEXT_PRINT},
		{'F', TRUE, FALSE, EDIT_FIND}, {'H', TRUE, FALSE, EDIT_REPLACE}, {'G', TRUE, FALSE, EDIT_GO_TO}, {'A', TRUE, FALSE, EDIT_ALL}, {VK_F3, FALSE, FALSE, EDIT_NEXT},
		{VK_F5, FALSE, FALSE, EDIT_TIME}};
	if (message->message != WM_KEYDOWN || (message->hwnd != edit && message->hwnd != window) || GetKeyState(VK_MENU) < 0)
		return 0;
	for (DWORD index = 0; index < sizeof keys / sizeof keys[0]; ++index)
		if (message->wParam == keys[index].key && (GetKeyState(VK_CONTROL) < 0) == keys[index].control && (GetKeyState(VK_SHIFT) < 0) == keys[index].shift)
			return keys[index].command;
	return 0;
}

static DWORD setting(const WCHAR *name, DWORD otherwise)
{
	DWORD value, size = sizeof value;
	return RegGetValueW(HKEY_CURRENT_USER, settings, name, RRF_RT_REG_DWORD, NULL, &value, &size) ? otherwise : value;
}

/* What follows the switches is the name as it stands, with blanks and all; ".txt" is added where nothing else is there. */
static WCHAR *named_file(const WCHAR *line)
{
	DWORD size = length(line);
	WCHAR *name;
	while (size && blank(line[size - 1]))
		--size;
	if (*line == L'"') {
		++line;
		for (size = 0; line[size] && line[size] != L'"'; ++size)
			;
	}
	if (!size)
		return NULL;
	name = duplicate(line, size);
	if (GetFileAttributesW(name) == INVALID_FILE_ATTRIBUTES) {
		const WCHAR *const last = last_part(name);
		DWORD dot = 0;
		while (last[dot] && last[dot] != L'.')
			++dot;
		if (!last[dot]) {
			WCHAR *const longer = allocate((size + 5) * sizeof(WCHAR));
			lstrcpyW(longer, name);
			lstrcatW(longer, L".txt");
			release(name);
			name = longer;
		}
	}
	return full_path(name);
}

int raven_tool_entry(void)
{
	const INITCOMMONCONTROLSEX controls = {sizeof controls, ICC_BAR_CLASSES};
	const WCHAR *line = GetCommandLineW();
	STARTUPINFOW about = {sizeof about};
	WNDCLASSEXW kind = {sizeof kind};
	BOOL print = FALSE, quoted = FALSE, printer = FALSE;
	DWORD room = sizeof font_look.lfFaceName;
	MSG message;
	module = GetModuleHandleW(NULL);
	start_tool();
	InitCommonControlsEx(&controls);
	for (; *line && (quoted || !blank(*line)); ++line)
		if (*line == L'"')
			quoted = !quoted;
	for (;;) {
		while (blank(*line))
			++line;
		if (*line != L'/' || !line[1])
			break;
		if (folded(line[1]) == L'P') {
			print = TRUE;
			printer = folded(line[2]) == L'T';
		} else if (folded(line[1]) != L'A' && folded(line[1]) != L'W') {
			break;
		}
		while (*line && !blank(*line))
			++line;
	}
	font_look.lfHeight = (LONG)setting(L"lfHeight", (DWORD)-15);
	font_look.lfWeight = FW_NORMAL;
	font_look.lfCharSet = DEFAULT_CHARSET;
	font_look.lfPitchAndFamily = FIXED_PITCH | FF_MODERN;
	if (RegGetValueW(HKEY_CURRENT_USER, settings, L"lfFaceName", RRF_RT_REG_SZ, NULL, font_look.lfFaceName, &room))
		lstrcpyW(font_look.lfFaceName, L"Consolas");
	font = CreateFontIndirectW(&font_look);
	wrap = setting(L"fWrap", FALSE) != 0;
	search_message = RegisterWindowMessageW(FINDMSGSTRINGW);
	kind.lpfnWndProc = window_proc;
	kind.hInstance = module;
	kind.hIcon = LoadIconW(NULL, (const WCHAR *)IDI_APPLICATION);
	kind.hCursor = LoadCursorW(NULL, (const WCHAR *)IDC_ARROW);
	kind.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
	kind.lpszClassName = L"Notepad";
	RegisterClassExW(&kind);
	if (!CreateWindowExW(0, L"Notepad", L"Untitled - Notepad", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, 760, 520, NULL, make_menu(), module, NULL))
		ExitProcess(1);
	make_status(setting(L"StatusBar", TRUE) != 0);
	WCHAR *const name = named_file(line);
	if (print) {
		/* "/pt file printer" names where it goes. */
		struct Arguments arguments;
		read_arguments(&arguments);
		if (name && read_document(printer && arguments.count > 1 ? full_path(arguments.items[1]) : name))
			print_document(FALSE, printer && arguments.count > 2 ? arguments.items[2] : NULL);
		ExitProcess(0);
	}
	GetStartupInfoW(&about);
	ShowWindow(window, about.dwFlags & STARTF_USESHOWWINDOW ? about.wShowWindow : SW_SHOWNORMAL);
	UpdateWindow(window);
	SetFocus(edit);
	if (name)
		open_or_make(name);
	while (GetMessageW(&message, NULL, 0, 0) > 0) {
		const UINT command = command_of(&message);
		if (search && IsDialogMessageW(search, &message))
			continue;
		if (command) {
			SendMessageW(window, WM_COMMAND, command, 0);
			continue;
		}
		TranslateMessage(&message);
		DispatchMessageW(&message);
		if (message.message == WM_KEYUP || message.message == WM_LBUTTONUP)
			show_place();
	}
	ExitProcess((UINT)message.wParam);
	return 0;
}
