#define WIN32_LEAN_AND_MEAN
#include <windows.h>

// The file functions of fileapifromapp.h, which behave as their plain forms under the app's access, reached through the contract an app of
// the Windows Runtime imports them from. The exit code names the first check that failed.

typedef BOOL (WINAPI *one_path)(const WCHAR *);
typedef BOOL (WINAPI *two_paths)(const WCHAR *, const WCHAR *);

int raven_entry(void)
{
	HMODULE set = LoadLibraryW(L"api-ms-win-core-file-fromapp-l1-1-0.dll");
	if (!set)
		return 1;
#define FIND(name) GetProcAddress(set, #name)
	BOOL (WINAPI *create_directory)(const WCHAR *, SECURITY_ATTRIBUTES *) = (void *)FIND(CreateDirectoryFromAppW);
	HANDLE (WINAPI *create_file)(const WCHAR *, DWORD, DWORD, SECURITY_ATTRIBUTES *, DWORD, DWORD, HANDLE) = (void *)FIND(CreateFileFromAppW);
	HANDLE (WINAPI *create_file2)(const WCHAR *, DWORD, DWORD, DWORD, void *) = (void *)FIND(CreateFile2FromAppW);
	BOOL (WINAPI *attributes)(const WCHAR *, GET_FILEEX_INFO_LEVELS, void *) = (void *)FIND(GetFileAttributesExFromAppW);
	BOOL (WINAPI *set_attributes)(const WCHAR *, DWORD) = (void *)FIND(SetFileAttributesFromAppW);
	BOOL (WINAPI *copy)(const WCHAR *, const WCHAR *, BOOL) = (void *)FIND(CopyFileFromAppW);
	two_paths move = (two_paths)FIND(MoveFileFromAppW);
	BOOL (WINAPI *replace)(const WCHAR *, const WCHAR *, const WCHAR *, DWORD, void *, void *) = (void *)FIND(ReplaceFileFromAppW);
	HANDLE (WINAPI *find)(const WCHAR *, FINDEX_INFO_LEVELS, void *, FINDEX_SEARCH_OPS, void *, DWORD) = (void *)FIND(FindFirstFileExFromAppW);
	one_path remove = (one_path)FIND(DeleteFileFromAppW), remove_directory = (one_path)FIND(RemoveDirectoryFromAppW);
	if (!create_directory || !create_file || !create_file2 || !attributes || !set_attributes || !copy || !move || !replace || !find || !remove ||
		!remove_directory)
		return 2;
	WCHAR folder[MAX_PATH], a[MAX_PATH], b[MAX_PATH], c[MAX_PATH];
	DWORD length = GetTempPathW(MAX_PATH - 20, folder);
	lstrcpyW(folder + length, L"fromapp");
	lstrcpyW(lstrcpyW(a, folder) + lstrlenW(folder), L"\\a.txt");
	lstrcpyW(lstrcpyW(b, folder) + lstrlenW(folder), L"\\b.txt");
	lstrcpyW(lstrcpyW(c, folder) + lstrlenW(folder), L"\\c.txt");
	if (!create_directory(folder, NULL))
		return 3;
	HANDLE file = create_file(a, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	DWORD written = 0;
	if (file == INVALID_HANDLE_VALUE || !WriteFile(file, "raven", 5, &written, NULL) || written != 5 || !CloseHandle(file))
		return 4;
	WIN32_FILE_ATTRIBUTE_DATA data;
	if (!attributes(a, GetFileExInfoStandard, &data) || data.nFileSizeLow != 5)
		return 5;
	if (!copy(a, b, TRUE) || copy(a, b, TRUE) || GetLastError() != ERROR_FILE_EXISTS || !move(b, c))
		return 6;
	WIN32_FIND_DATAW found;
	HANDLE search = find(c, FindExInfoBasic, &found, FindExSearchNameMatch, NULL, 0);
	if (search == INVALID_HANDLE_VALUE || lstrcmpiW(found.cFileName, L"c.txt") || !FindClose(search))
		return 7;
	if (!set_attributes(c, FILE_ATTRIBUTE_READONLY) || !(GetFileAttributesW(c) & FILE_ATTRIBUTE_READONLY) ||
		!set_attributes(c, FILE_ATTRIBUTE_NORMAL))
		return 8;
	// The replacement takes the place of the file it replaces and is gone under its own name.
	if (!replace(a, c, NULL, 0, NULL, NULL) || GetFileAttributesW(c) != INVALID_FILE_ATTRIBUTES)
		return 9;
	file = create_file2(c, GENERIC_WRITE, 0, CREATE_NEW, NULL);
	if (file == INVALID_HANDLE_VALUE || !CloseHandle(file))
		return 10;
	if (!remove(a) || !remove(c) || remove(c) || !remove_directory(folder))
		return 11;
	return 0;
}
