/* The groups of a list view: which items show, where they and the headers lie, and what a program is told of them. The exit code names the
   first check that failed. */
#include <windows.h>
#include <commctrl.h>

static HWND list;
static int row, header;

static LRESULT tell(UINT message, WPARAM wparam, LPARAM lparam)
{
	return SendMessageW(list, message, wparam, lparam);
}

static LRESULT add_group(int index, int id, const WCHAR *name)
{
	LVGROUP group = {sizeof(group), LVGF_HEADER | LVGF_GROUPID};
	group.pszHeader = (WCHAR *)name;
	group.iGroupId = id;
	return tell(LVM_INSERTGROUP, index, (LPARAM)&group);
}

/* Every item goes in at the top, so the last one added has index 0. */
static void add_item(const WCHAR *name, int group)
{
	LVITEMW item = {LVIF_TEXT | LVIF_GROUPID};
	item.pszText = (WCHAR *)name;
	item.iGroupId = group;
	tell(LVM_INSERTITEMW, 0, (LPARAM)&item);
}

/* The top of an item, or -1 for one that does not show. */
static int top_of(int index)
{
	RECT area = {LVIR_BOUNDS};
	return tell(LVM_GETITEMRECT, index, (LPARAM)&area) ? area.top : -1;
}

static RECT group_area(int id, int kind)
{
	RECT area = {0, kind};
	if (!tell(LVM_GETGROUPRECT, id, (LPARAM)&area))
		area.top = -1;
	return area;
}

static BOOL set_state(int id, UINT mask, UINT state)
{
	LVGROUP group = {sizeof(group), LVGF_STATE};
	group.stateMask = mask;
	group.state = state;
	return tell(LVM_SETGROUPINFO, id, (LPARAM)&group) == id;
}

static int CALLBACK by_index(LPARAM left, LPARAM right, LPARAM data)
{
	return (int)(left - right);
}

static HWND make_list(HWND panel)
{
	LVCOLUMNW column = {LVCF_WIDTH};
	column.cx = 60;
	list = CreateWindowExW(0, WC_LISTVIEWW, NULL, WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_NOCOLUMNHEADER, 0, 0, 200, 300, panel, NULL, NULL, NULL);
	tell(LVM_INSERTCOLUMNW, 0, (LPARAM)&column);
	return list;
}

/* The sixth version of the controls, which a program asks for in its manifest. */
static HANDLE sixth_version(void)
{
	static const char text[] = "<assembly xmlns=\"urn:schemas-microsoft-com:asm.v1\" manifestVersion=\"1.0\"><dependency><dependentAssembly>"
		"<assemblyIdentity type=\"win32\" name=\"Microsoft.Windows.Common-Controls\" version=\"6.0.0.0\" processorArchitecture=\"*\" "
		"publicKeyToken=\"6595b64144ccf1df\" language=\"*\"/></dependentAssembly></dependency></assembly>";
	WCHAR directory[MAX_PATH], path[MAX_PATH];
	DWORD written;
	if (!GetTempPathW(MAX_PATH, directory) || !GetTempFileNameW(directory, L"grp", 0, path))
		return INVALID_HANDLE_VALUE;
	HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	WriteFile(file, text, sizeof(text) - 1, &written, NULL);
	CloseHandle(file);
	ACTCTXW context = {sizeof(context)};
	context.lpSource = path;
	HANDLE made = CreateActCtxW(&context);
	DeleteFileW(path);
	return made;
}

/* The group of A, B and C over that of D; the names are the order in which the items came. */
static int check_rows(void)
{
	enum { d, c, b, a, early };
	add_item(L"Early", 10);
	if (add_group(-1, 10, L"First") != 0 || add_group(-1, 30, L"Empty") != 1 || add_group(1, 20, L"Second") != 1 || add_group(-1, 20, L"Again") != -1)
		return 3;
	add_item(L"A", 10);
	add_item(L"B", 10);
	add_item(L"C", 10);
	add_item(L"D", 20);
	row = top_of(b) - top_of(a);
	row = row < 0 ? -row : row;
	if (tell(LVM_ENABLEGROUPVIEW, TRUE, 0) != 1 || tell(LVM_ENABLEGROUPVIEW, TRUE, 0) || !tell(LVM_ISGROUPVIEWENABLED, 0, 0))
		return 4;
	const RECT label = group_area(10, LVGGR_LABEL), over = group_area(10, LVGGR_HEADER);
	const int font = label.bottom - label.top;
	header = over.bottom;
	if (label.left != 10 || label.top != 2 || over.top || (header != font + 6 && header != font + 14))
		return 5;
	if (top_of(a) != header || top_of(b) != header + row || top_of(c) != header + 2 * row || top_of(d) != 2 * header + 3 * row + 3)
		return 6;
	/* An item that came before its group stays in none: it has no place, and the question for it leaves the point as it was. */
	POINT at = {77, 88};
	if (top_of(early) != -1 || !tell(LVM_GETITEMPOSITION, early, (LPARAM)&at) || at.x != 77 || at.y != 88)
		return 7;
	const RECT second = group_area(20, LVGGR_GROUP), empty = group_area(30, LVGGR_GROUP);
	if (second.top != top_of(d) - header || second.bottom != top_of(d) + row + 3 || empty.top != second.bottom || empty.bottom != empty.top + header)
		return 8;
	if (tell(LVM_GETNEXTITEM, a, LVNI_BELOW) != b || tell(LVM_GETNEXTITEM, c, LVNI_BELOW) != d || tell(LVM_GETNEXTITEM, d, LVNI_BELOW) != -1)
		return 9;
	tell(LVM_SORTITEMSEX, 0, (LPARAM)by_index);
	return top_of(c) != header || top_of(b) != header + row || top_of(a) != header + 2 * row ? 10 : 0;
}

/* The line under or beside a name, as the window shows it. */
static BOOL line_drawn(void)
{
	const RECT area = group_area(20, LVGGR_HEADER), label = group_area(20, LVGGR_LABEL);
	const BOOL themed = area.bottom - label.bottom == 4;
	UpdateWindow(list);
	HDC dc = GetDC(list);
	const COLORREF seen = themed ? GetPixel(dc, area.right - 12, (label.top + label.bottom) / 2) : GetPixel(dc, 0, label.bottom + 5);
	ReleaseDC(list, dc);
	return seen == (themed ? RGB(178, 193, 224) : GetSysColor(COLOR_GRADIENTACTIVECAPTION));
}

