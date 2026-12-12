#include <windows.h>
#include <winioctl.h>

// Reparse points through DeviceIoControl: an empty directory becomes a mount point (a junction) to another directory, whose file is
// then reached through it; FSCTL_GET_REPARSE_POINT reads the junction back, FSCTL_DELETE_REPARSE_POINT leaves an empty directory, and
// a plain file is not a reparse point. Links made through a junction stay in the prefix. Returns 0, or the number of the check that failed.
static void append(WCHAR *to, const WCHAR *text)
{
	while (*to)
		++to;
	while ((*to++ = *text++))
		;
}

static int ends_with(const WCHAR *text, unsigned length, const WCHAR *tail)
{
	unsigned count = 0;
	while (tail[count])
		++count;
	if (length < count)
		return 0;
	for (unsigned index = 0; index < count; ++index)
		if (text[length - count + index] != tail[index])
			return 0;
	return 1;
}

// Makes an open empty file or directory a reparse point: a mount point, or a symbolic link (relative with flags 1). REPARSE_DATA_BUFFER:
// the substitute name, then an empty print name.
static BOOL set_reparse(HANDLE handle, DWORD tag, const WCHAR *name, DWORD flags)
{
	static __attribute__((aligned(8))) BYTE data[1024];
	const USHORT at = tag == IO_REPARSE_TAG_MOUNT_POINT ? 16 : 20;
	USHORT length = 0;
	while (name[length])
		++length;
	USHORT *words = (USHORT *)(data + 4);
	*(DWORD *)data = tag;
	words[0] = (USHORT)(at - 8 + (length + 2) * 2);
	words[1] = words[2] = words[5] = 0;
	words[3] = (USHORT)(length * 2);
	words[4] = (USHORT)((length + 1) * 2);
	*(DWORD *)(data + 16) = flags;
	WCHAR *names = (WCHAR *)(data + at);
	for (USHORT index = 0; index < length; ++index)
		names[index] = name[index];
	names[length] = names[length + 1] = 0;
	DWORD returned = 0;
	return DeviceIoControl(handle, FSCTL_SET_REPARSE_POINT, data, 8 + words[0], NULL, 0, &returned, NULL);
}

static int reads_inside(const WCHAR *path)
{
	char text[8] = {0};
	DWORD count = 0;
	HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return 0;
	const BOOL read = ReadFile(file, text, sizeof text - 1, &count, NULL);
	CloseHandle(file);
	return read && !lstrcmpA(text, "inside");
}

// A relative link is resolved as Windows resolves it: from the folder that really holds it, its ".." by name, none past the drive's root
// (MS-FSCC 2.1.2.4). C:\raven-links\d\...\d\j (32 folders d) is a junction to C:\, so 33 ".." from inside j leave drive_c: refused. A
// link into j and back out with ".." leads to C:\raven-links\etc\passwd. A hard link that would carry a relative link out is refused
// and leaves no name; one to a relative link inside is that link. A link in a host folder granted for writing may still be made to a
// place in the prefix, and a link to the prefix's own files beside its drives is refused.
static int link_checks(void)
{
	static WCHAR base[] = L"C:\\raven-links", folder[MAX_PATH], path[MAX_PATH], up[160], down[240];
	append(folder, base);
	append(folder, L"\\etc");
	CreateDirectoryW(base, NULL);
	CreateDirectoryW(folder, NULL);
	append(path, folder);
	append(path, L"\\passwd");
	HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	DWORD written;
	if (file == INVALID_HANDLE_VALUE || !WriteFile(file, "inside", 6, &written, NULL))
		return 15;
	CloseHandle(file);
	folder[0] = 0;
	append(folder, base);
	for (int level = 0; level < 32; ++level) {
		append(folder, L"\\d");
		append(down, L"d\\");
		CreateDirectoryW(folder, NULL);
	}
	for (int level = 0; level < 33; ++level)
		append(up, L"..\\");
	append(up, L"etc\\passwd");
	append(down, L"j\\");
	append(down, up);
	append(folder, L"\\j");
	if (!CreateDirectoryW(folder, NULL))
		return 16;
	HANDLE junction = CreateFileW(folder, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
	if (junction == INVALID_HANDLE_VALUE || !set_reparse(junction, IO_REPARSE_TAG_MOUNT_POINT, L"\\??\\C:\\", 0))
		return 17;
	CloseHandle(junction);
	// Through FSCTL_SET_REPARSE_POINT and CreateSymbolicLinkW, in j: 33 ".." from drive_c.
	path[0] = 0;
	append(path, folder);
	append(path, L"\\raven-link-a");
	file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return 18;
	const BOOL linked = set_reparse(file, IO_REPARSE_TAG_SYMLINK, up, 1);
	DWORD error = GetLastError();
	CloseHandle(file);
	if (linked || error != ERROR_ACCESS_DENIED)
		return 19;
	path[0] = 0;
	append(path, folder);
	append(path, L"\\raven-link-b");
	if (CreateSymbolicLinkW(path, up, 0) || GetLastError() != ERROR_ACCESS_DENIED)
		return 20;
	// A link to j, then out of it: by name C:\raven-links\etc\passwd.
	path[0] = 0;
	append(path, base);
	append(path, L"\\through");
	file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
	if (file == INVALID_HANDLE_VALUE || !set_reparse(file, IO_REPARSE_TAG_SYMLINK, down, 1))
		return 21;
	CloseHandle(file);
	if (!reads_inside(path))
		return 22;
	// In C:\raven-links\d\...\d, 33 ".." lead to C:\ by name; a hard link to that link in C:\raven-links would lead out of the prefix.
	WCHAR *end = folder;
	while (*end)
		++end;
	end[-2] = 0;
	path[0] = 0;
	append(path, folder);
	append(path, L"\\deep");
	if (!CreateSymbolicLinkW(path, up, 0))
		return 23;
	if (CreateHardLinkW(L"C:\\raven-links\\hard", path, NULL) || GetLastError() != ERROR_ACCESS_DENIED ||
		GetFileAttributesW(L"C:\\raven-links\\hard") != INVALID_FILE_ATTRIBUTES)
		return 24;
	// A hard link to a relative link that stays inside is that link: a second name of the link itself, not of its target.
	if (!CreateSymbolicLinkW(L"C:\\raven-links\\near", L"etc\\passwd", 0) || !CreateHardLinkW(L"C:\\raven-links\\near2", L"C:\\raven-links\\near", NULL) ||
		!(GetFileAttributesW(L"C:\\raven-links\\near2") & FILE_ATTRIBUTE_REPARSE_POINT) || !reads_inside(L"C:\\raven-links\\near2"))
		return 28;
	BY_HANDLE_FILE_INFORMATION about;
	file = CreateFileW(L"C:\\raven-links\\near2", 0, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
	const BOOL known = file != INVALID_HANDLE_VALUE && GetFileInformationByHandle(file, &about);
	CloseHandle(file);
	if (!known || about.nNumberOfLinks != 2)
		return 29;
	// The last word of the command line: a host folder granted for writing, as Z:<prefix>.granted; the prefix is granted too.
	const WCHAR *line = GetCommandLineW(), *granted = line;
	for (; *line; ++line)
		if (*line == L' ')
			granted = line + 1;
	path[0] = 0;
	append(path, granted);
	append(path, L"\\raven-z-link");
	if (granted[0] != L'Z' || !CreateSymbolicLinkW(path, L"C:\\raven-links\\etc\\passwd", 0))
		return 25;
	// A junction to the prefix's trusted package publishers, which the program may not change, by its Z: path.
	path[0] = 0;
	append(path, L"\\??\\");
	append(path, granted);
	end = path;
	while (*end)
		++end;
	end[-8] = 0;
	append(path, L"\\msix-trusted-publishers");
	folder[0] = 0;
	append(folder, base);
	append(folder, L"\\publishers");
	if (!CreateDirectoryW(folder, NULL))
		return 26;
	junction = CreateFileW(folder, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
	if (junction == INVALID_HANDLE_VALUE)
		return 26;
	const BOOL published = set_reparse(junction, IO_REPARSE_TAG_MOUNT_POINT, path, 0);
	error = GetLastError();
	CloseHandle(junction);
	if (published || error != ERROR_ACCESS_DENIED)
		return 27;
	// A symbolic link and a hard link to the prefix's registry, by its Z: path.
	path[0] = 0;
	append(path, granted);
	end = path;
	while (*end)
		++end;
	end[-8] = 0;
	append(path, L"\\registry.dat");
	if (CreateSymbolicLinkW(L"C:\\raven-links\\reg", path, 0) || GetLastError() != ERROR_ACCESS_DENIED)
		return 30;
	if (CreateHardLinkW(L"C:\\raven-links\\key", path, NULL) || GetLastError() != ERROR_ACCESS_DENIED)
		return 31;
	// Moving a relative link or its parent folder to a shallower folder must not let its target leave the drives.
	if (!CreateDirectoryW(L"C:\\raven-links\\d1", NULL) || !CreateDirectoryW(L"C:\\raven-links\\d1\\d2", NULL) ||
		!CreateSymbolicLinkW(L"C:\\raven-links\\d1\\d2\\m", L"..\\..\\..\\etc\\passwd", 0))
		return 32;
	if (MoveFileW(L"C:\\raven-links\\d1\\d2\\m", L"C:\\raven-links\\m") || GetLastError() != ERROR_ACCESS_DENIED ||
		GetFileAttributesW(L"C:\\raven-links\\m") != INVALID_FILE_ATTRIBUTES)
		return 33;
	if (MoveFileW(L"C:\\raven-links\\d1\\d2", L"C:\\raven-links\\d2_moved") || GetLastError() != ERROR_ACCESS_DENIED ||
		GetFileAttributesW(L"C:\\raven-links\\d2_moved") != INVALID_FILE_ATTRIBUTES)
		return 34;
	// A relative link moved to a shallower folder where its target still stays in the drives succeeds.
	if (!CreateSymbolicLinkW(L"C:\\raven-links\\d1\\d2\\safe", L"..\\..\\etc\\passwd", 0) ||
		!MoveFileW(L"C:\\raven-links\\d1\\d2\\safe", L"C:\\raven-links\\d1\\safe") ||
		!(GetFileAttributesW(L"C:\\raven-links\\d1\\safe") & FILE_ATTRIBUTE_REPARSE_POINT))
		return 35;
	return 0;
}

int raven_entry(void)
{
	static WCHAR root[MAX_PATH], target[MAX_PATH + 32], link[MAX_PATH + 32], inside[MAX_PATH + 64], file[MAX_PATH + 64];
	static __attribute__((aligned(8))) BYTE buffer[1024];
	if (!GetTempPathW(MAX_PATH, root))
		return 1;
	append(target, root);
	append(target, L"raven-junction-target");
	append(link, root);
	append(link, L"raven-junction-link");
	append(file, target);
	append(file, L"\\inside.txt");
	CreateDirectoryW(target, NULL);
	RemoveDirectoryW(link);
	if (!CreateDirectoryW(link, NULL))
		return 2;
	HANDLE created = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	DWORD written;
	if (created == INVALID_HANDLE_VALUE || !WriteFile(created, "hi", 2, &written, NULL))
		return 3;
	CloseHandle(created);
	static WCHAR substitute[MAX_PATH + 40];
	append(substitute, L"\\??\\");
	append(substitute, target);
	HANDLE directory = CreateFileW(link, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
	if (directory == INVALID_HANDLE_VALUE)
		return 4;
	if (!set_reparse(directory, IO_REPARSE_TAG_MOUNT_POINT, substitute, 0))
		return 5;
	CloseHandle(directory);
	DWORD returned = 0, *tag = (DWORD *)buffer;
	USHORT *words = (USHORT *)(buffer + 4);
	if (!(GetFileAttributesW(link) & FILE_ATTRIBUTE_REPARSE_POINT))
		return 6;
	append(inside, link);
	append(inside, L"\\inside.txt");
	HANDLE through = CreateFileW(inside, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	char read[4] = {0};
	if (through == INVALID_HANDLE_VALUE || !ReadFile(through, read, sizeof read, &returned, NULL) || returned != 2 || read[0] != 'h')
		return 7;
	CloseHandle(through);
	directory = CreateFileW(link, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
	if (directory == INVALID_HANDLE_VALUE)
		return 8;
	if (!DeviceIoControl(directory, FSCTL_GET_REPARSE_POINT, NULL, 0, buffer, sizeof buffer, &returned, NULL) || tag[0] != IO_REPARSE_TAG_MOUNT_POINT)
		return 9;
	if (!ends_with((WCHAR *)(buffer + 16 + words[2]), words[3] / 2, L"raven-junction-target"))
		return 10;
	tag[0] = IO_REPARSE_TAG_MOUNT_POINT;
	words[0] = 0;
	if (!DeviceIoControl(directory, FSCTL_DELETE_REPARSE_POINT, buffer, 8, NULL, 0, &returned, NULL))
		return 11;
	CloseHandle(directory);
	if (GetFileAttributesW(link) & FILE_ATTRIBUTE_REPARSE_POINT)
		return 12;
	HANDLE plain = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
	if (plain == INVALID_HANDLE_VALUE)
		return 13;
	if (DeviceIoControl(plain, FSCTL_GET_REPARSE_POINT, NULL, 0, buffer, sizeof buffer, &returned, NULL) || GetLastError() != ERROR_NOT_A_REPARSE_POINT)
		return 14;
	CloseHandle(plain);
	DeleteFileW(file);
	RemoveDirectoryW(link);
	RemoveDirectoryW(target);
	return link_checks();
}
