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

