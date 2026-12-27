// A report list used as a log: every line is added at the end and scrolled into view, as an installer's details page does with each file.
// The control's own calls to GetTextExtentPoint32W are counted: a line may not cost a measurement of every line before it. List view, whose
// columns are as wide as the widest text, still measures. The exit code names the first check that failed.
#include <windows.h>
#include <commctrl.h>

#define LINES 200

typedef BOOL (WINAPI *extent_function)(HDC, LPCWSTR, int, LPSIZE);
static extent_function real_extent;
static int measured;

static BOOL WINAPI counted_extent(HDC dc, LPCWSTR text, int length, LPSIZE size)
{
	++measured;
	return real_extent(dc, text, length, size);
}

static BOOL count_measurements(void)
{
	BYTE *base = (BYTE *)GetModuleHandleW(L"comctl32.dll");
	if (!base)
		return FALSE;
	IMAGE_NT_HEADERS *headers = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
	IMAGE_IMPORT_DESCRIPTOR *import = (IMAGE_IMPORT_DESCRIPTOR *)(base +
		headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
	for (; import->Name; ++import) {
		if (lstrcmpiA((const char *)base + import->Name, "gdi32.dll"))
			continue;
		IMAGE_THUNK_DATA *name = (IMAGE_THUNK_DATA *)(base + import->OriginalFirstThunk);
		IMAGE_THUNK_DATA *address = (IMAGE_THUNK_DATA *)(base + import->FirstThunk);
		for (; name->u1.AddressOfData; ++name, ++address) {
			DWORD old;
			if (IMAGE_SNAP_BY_ORDINAL(name->u1.Ordinal) ||
				lstrcmpA((const char *)((IMAGE_IMPORT_BY_NAME *)(base + name->u1.AddressOfData))->Name, "GetTextExtentPoint32W"))
				continue;
			if (!VirtualProtect(&address->u1.Function, sizeof address->u1.Function, PAGE_READWRITE, &old))
				return FALSE;
			real_extent = (extent_function)address->u1.Function;
			address->u1.Function = (ULONG_PTR)counted_extent;
			return VirtualProtect(&address->u1.Function, sizeof address->u1.Function, old, &old);
		}
	}
	return FALSE;
}

int raven_entry(void)
{
	INITCOMMONCONTROLSEX classes = {sizeof classes, ICC_LISTVIEW_CLASSES};
	InitCommonControlsEx(&classes);
	HWND list = CreateWindowExW(0, WC_LISTVIEWW, NULL, WS_POPUP | WS_VISIBLE | LVS_REPORT | LVS_NOCOLUMNHEADER, 0, 0, 300, 200, NULL,
		NULL, NULL, NULL);
	if (!list)
		return 1;
	if (!count_measurements())
		return 2;
	const HGDIOBJ font = GetStockObject(DEFAULT_GUI_FONT);
	SendMessageW(list, WM_SETFONT, (WPARAM)font, FALSE);
	LVCOLUMNW column = {LVCF_WIDTH};
	column.cx = 280;
	SendMessageW(list, LVM_INSERTCOLUMNW, 0, (LPARAM)&column);
	static WCHAR longest[] = L"Extract: a file whose name is far longer than the names of all the other files in the log";
	LVITEMW item = {LVIF_TEXT};
	for (int line = 0; line < LINES; ++line) {
		item.iItem = line;
		item.pszText = line == LINES / 2 ? longest : L"Extract: file.dll";
		if (SendMessageW(list, LVM_INSERTITEMW, 0, (LPARAM)&item) != line)
			return 3;
		if (!SendMessageW(list, LVM_ENSUREVISIBLE, line, FALSE))
			return 4;
	}
	if (measured > LINES)
		return 5;

	// The view changes after the texts are in: its column width is still that of the longest one.
	SIZE size = {0};
	HDC dc = GetDC(list);
	SelectObject(dc, font);
	GetTextExtentPoint32W(dc, longest, lstrlenW(longest), &size);
	ReleaseDC(list, dc);
	if (SendMessageW(list, LVM_SETVIEW, LV_VIEW_LIST, 0) != 1)
		return 6;
	const int width = (int)SendMessageW(list, LVM_GETCOLUMNWIDTH, 0, 0);
	DestroyWindow(list);
	if (!size.cx || width < size.cx)
		return 7;
	return measured >= LINES ? 0 : 8;
}
