#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* One file search read by two threads, which together get each name once, in order for each; searches left halfway, many of them open at
 * once; and an entry's data against the file's own. Returns 0, or the number of the check that failed. */

#define FILES 700

static HANDLE search;
static volatile LONG seen[FILES], wrong;
static WCHAR path[MAX_PATH];

static int number(const WCHAR *name)
{
	int value = 0;
	if (*name++ != L'n') return -1;
	for (; *name >= L'0' && *name <= L'9'; ++name) value = value * 10 + *name - L'0';
	return lstrcmpW(name, L".dat") || value >= FILES + 1000 || value < 1000 ? -1 : value - 1000;
}

static int count(const WIN32_FIND_DATAW *data, int last)
{
	const int at = number(data->cFileName);
	if (at <= last || data->nFileSizeLow != (DWORD)(at % 7) || data->nFileSizeHigh || !(data->dwFileAttributes & FILE_ATTRIBUTE_ARCHIVE))
		InterlockedIncrement(&wrong);
	else
		InterlockedIncrement(&seen[at]);
	return at;
}

static DWORD WINAPI walk(LPVOID unused)
{
	WIN32_FIND_DATAW data;
	int last = -1;
	(void)unused;
	while (FindNextFileW(search, &data)) last = count(&data, last);
	if (GetLastError() != ERROR_NO_MORE_FILES) InterlockedIncrement(&wrong);
	return 0;
}

static void name_file(int index) { wsprintfW(path, L"C:\\shared-search\\n%d.dat", index + 1000); }

static int searches(void)
{
	WIN32_FIND_DATAW data;
	HANDLE open[40], thread;
	DWORD id;
	search = FindFirstFileW(L"C:\\shared-search\\*.DAT", &data);
	if (search == INVALID_HANDLE_VALUE) return 3;
	count(&data, -1);
	if (!(thread = CreateThread(NULL, 0, walk, NULL, 0, &id))) return 4;
	walk(NULL);
	WaitForSingleObject(thread, INFINITE);
	CloseHandle(thread);
	if (!FindClose(search) || wrong) return 5;
	for (int index = 0; index < FILES; ++index)
		if (seen[index] != 1) return 6;
	for (int round = 0; round < 3; ++round) {
		for (int index = 0; index < 40; ++index) {
			if ((open[index] = FindFirstFileW(L"C:\\shared-search\\n*", &data)) == INVALID_HANDLE_VALUE) return 7;
			for (int step = 1; step <= index * 5; ++step)
				if (!FindNextFileW(open[index], &data) || number(data.cFileName) != step) return 8;
		}
		for (int index = 0; index < 40; ++index)
			if (!FindNextFileW(open[index], &data) || number(data.cFileName) != index * 5 + 1 || !FindClose(open[index])) return 9;
	}
	if (FindNextFileW(open[0], &data) || GetLastError() != ERROR_INVALID_HANDLE) return 10;
	return 0;
}

void raven_entry(void)
{
	DWORD written;
	int failed = CreateDirectoryW(L"C:\\shared-search", NULL) ? 0 : 1;
	for (int index = 0; index < FILES && !failed; ++index) {
		name_file(index);
		const HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
		if (file == INVALID_HANDLE_VALUE || (index % 7 && !WriteFile(file, "sevenof", index % 7, &written, NULL)) || !CloseHandle(file)) failed = 2;
	}
	if (!failed) failed = searches();
	for (int index = 0; index < FILES; ++index) {
		name_file(index);
		DeleteFileW(path);
	}
	RemoveDirectoryW(L"C:\\shared-search");
	ExitProcess((UINT)failed);
}
