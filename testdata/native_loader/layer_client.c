#include <windows.h>

/* Programs of one prefix that see each other without changing each other. One program plays every part, chosen by its first option:
   --seed     leaves the files and the value every program shares (run as setup-seed.exe, an installation of its own);
   --install  installs (run as setup-layer.exe): itself as C:\Program Files\LayerApp\layer-app.exe, a settings file and a key beside it,
              and a copy of itself as C:\Windows\layer-check.exe, which belongs to the system;
   --use      runs as the installed program: changes its own things and the shared ones and makes new ones, checks that it sees all of
              it, and has layer-check.exe, which another identity starts, check that the shared things are unchanged and the new ones
              there;
   --base     checks the shared things as every other program sees them;
   --fresh    checks, as the installed program again, that it sees the shared things unchanged once its layer is gone, and what it made
              still there;
   --portable changes a shared file and a shared value as a program nothing installed, run from the host, and checks that it sees its
              changes; it starts C:\\Tools\\LayerHelper\\layer-helper.exe, which nothing installed either and which ran alone before, as
              a launcher starts its service; then, as a
              launcher does, it puts a game of its own in the prefix and starts it, and sees the game's change to the game's data;
   --alone    is that helper run alone, which gives it the folder it runs from;
   --helper   is that helper: it sees the value the program that started it changed;
   --game     is that game: it updates its data beside it. */

static BOOL write_text(const WCHAR *path, const char *text)
{
	HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return FALSE;
	DWORD length = 0, written = 0;
	while (text[length])
		++length;
	const BOOL done = WriteFile(file, text, length, &written, NULL) && written == length;
	CloseHandle(file);
	return done;
}

static BOOL holds(const WCHAR *path, const char *text)
{
	HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return FALSE;
	char buffer[64];
	DWORD read = 0;
	const BOOL done = ReadFile(file, buffer, sizeof buffer, &read, NULL);
	CloseHandle(file);
	DWORD index = 0;
	for (; text[index]; ++index)
		if (index >= read || buffer[index] != text[index])
			return FALSE;
	return done && index == read;
}

static BOOL present(const WCHAR *path)
{
	return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

static BOOL set_level(const WCHAR *key_name, const WCHAR *name, DWORD level)
{
	HKEY key;
	if (RegCreateKeyExW(HKEY_CURRENT_USER, key_name, 0, NULL, 0, KEY_WRITE, NULL, &key, NULL))
		return FALSE;
	const LONG written = RegSetValueExW(key, name, 0, REG_DWORD, (const BYTE *)&level, sizeof level);
	RegCloseKey(key);
	return !written;
}

static DWORD level_of(const WCHAR *key_name, const WCHAR *name)
{
	DWORD level = 0, size = sizeof level;
	HKEY key;
	if (RegOpenKeyExW(HKEY_CURRENT_USER, key_name, 0, KEY_READ, &key))
		return 0;
	if (RegQueryValueExW(key, name, NULL, NULL, (BYTE *)&level, &size))
		level = 0;
	RegCloseKey(key);
	return level;
}

/* Which of the names starting with layer- a listing of C:\ shows: 1 for layer-shared.txt, 2 for layer-other.txt, 4 for layer-new.txt. */
static int listed(void)
{
	WIN32_FIND_DATAW found;
	HANDLE search = FindFirstFileW(L"C:\\layer-*", &found);
	if (search == INVALID_HANDLE_VALUE)
		return 0;
	int seen = 0;
	do {
		const WCHAR *name = found.cFileName;
		if (name[6] == L's')
			seen |= 1;
		else if (name[6] == L'o')
			seen |= 2;
		else if (name[6] == L'n')
			seen |= 4;
	} while (FindNextFileW(search, &found));
	FindClose(search);
	return seen;
}

static BOOL option(const WCHAR *line, WCHAR letter)
{
	for (; *line; ++line)
		if (line[0] == L'-' && line[1] == L'-' && line[2] == letter)
			return TRUE;
	return FALSE;
}

/* The shared things as every program but the installed one sees them, after the installed one ran. */
/* Starts a program and gives back its exit code, or `failed` when it does not start. */
static int run(WCHAR *command, int failed)
{
	STARTUPINFOW startup = {sizeof startup};
	PROCESS_INFORMATION process;
	if (!CreateProcessW(NULL, command, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process))
		return failed;
	WaitForSingleObject(process.hProcess, 120000);
	DWORD code = 1;
	GetExitCodeProcess(process.hProcess, &code);
	CloseHandle(process.hThread);
	CloseHandle(process.hProcess);
	return (int)code;
}

static int check_base(void)
{
	if (!holds(L"C:\\layer-shared.txt", "base"))
		return 20;
	if (!present(L"C:\\layer-other.txt"))
		return 21;
	/* What the installed program made where nothing was is its own, and every program sees it. */
	if (!holds(L"C:\\layer-new.txt", "new"))
		return 22;
	if (level_of(L"Software\\RavenShared", L"Level") != 1 || level_of(L"Software\\LayerMade", L"Made") != 1)
		return 23;
	if (listed() != 7)
		return 24;
	/* What the installed program owns it changed in place, for everyone. */
	if (!holds(L"C:\\Program Files\\LayerApp\\settings.txt", "used"))
		return 25;
	if (level_of(L"Software\\LayerApp", L"Version") != 2)
		return 26;
	if (!holds(L"C:\\LayerLinks\\current\\version.txt", "v1"))
		return 27;
	return 0;
}

int raven_entry(void)
{
	const WCHAR *line = GetCommandLineW();
	if (option(line, L's')) {
		if (!write_text(L"C:\\layer-shared.txt", "base") || !write_text(L"C:\\layer-other.txt", "other") ||
			!write_text(L"C:\\link-source.txt", "base") || !CreateDirectoryW(L"C:\\LinkFar", NULL) ||
			!write_text(L"C:\\LinkFar\\far-source.txt", "base") || !CreateDirectoryW(L"C:\\LinkFar\\sub", NULL) ||
			!write_text(L"C:\\LinkFar\\sub\\gone.txt", "base") || !CreateDirectoryW(L"C:\\LinkGame", NULL) ||
			!CreateDirectoryW(L"C:\\LinkGame\\new", NULL) || !write_text(L"C:\\LinkGame\\data.pak", "base") ||
			!write_text(L"C:\\LinkGame\\new\\data.pak", "new"))
			return 1;
		/* A folder of versions and a link to the current one, as an updater leaves them. */
		if (!CreateDirectoryW(L"C:\\LayerLinks", NULL) || !CreateDirectoryW(L"C:\\LayerLinks\\v1", NULL) ||
			!write_text(L"C:\\LayerLinks\\v1\\version.txt", "v1") ||
			!CreateSymbolicLinkW(L"C:\\LayerLinks\\current", L"v1", SYMBOLIC_LINK_FLAG_DIRECTORY))
			return 18;
		return set_level(L"Software\\RavenShared", L"Level", 1) ? 0 : 2;
	}
	if (option(line, L'i')) {
		WCHAR self[MAX_PATH];
		if (!GetModuleFileNameW(NULL, self, MAX_PATH))
			return 3;
		CreateDirectoryW(L"C:\\Program Files\\LayerApp", NULL);
		if (!CopyFileW(self, L"C:\\Program Files\\LayerApp\\layer-app.exe", FALSE) || !CopyFileW(self, L"C:\\Windows\\layer-check.exe", FALSE))
			return 4;
		if (!write_text(L"C:\\Program Files\\LayerApp\\settings.txt", "installed"))
			return 5;
		return set_level(L"Software\\LayerApp", L"Version", 1) ? 0 : 6;
	}
	if (option(line, L'u')) {
		if (!write_text(L"C:\\Program Files\\LayerApp\\settings.txt", "used"))
			return 7;
		/* A link that fails leaves no copy of a shared file in its layer (the test looks): here the new name's folder is missing. */
		if (CreateHardLinkW(L"C:\\link-missing\\linked.txt", L"C:\\link-source.txt", NULL) || GetLastError() != ERROR_PATH_NOT_FOUND)
			return 51;
		/* Here the copy lands on another file system than the new name: the test moves the layer's LinkFar folder elsewhere. */
		if (CreateHardLinkW(L"C:\\far-linked.txt", L"C:\\LinkFar\\far-source.txt", NULL) || GetLastError() != ERROR_NOT_SAME_DEVICE)
			return 52;
		/* A shared file it deleted comes back in its layer as a link to another file, as a mod manager replaces a game file. */
		if (!DeleteFileW(L"C:\\LinkGame\\data.pak") || !CreateHardLinkW(L"C:\\LinkGame\\data.pak", L"C:\\LinkGame\\new\\data.pak", NULL) ||
			!holds(L"C:\\LinkGame\\data.pak", "new"))
			return 53;
		/* A link that fails at a name it deleted leaves that name deleted: here the layer's folder for it lands on another file system. */
		if (!DeleteFileW(L"C:\\LinkFar\\sub\\gone.txt") || CreateHardLinkW(L"C:\\LinkFar\\sub\\gone.txt", L"C:\\link-source.txt", NULL) ||
			GetLastError() != ERROR_NOT_SAME_DEVICE || present(L"C:\\LinkFar\\sub\\gone.txt"))
			return 54;
		/* A second name for a shared file it has not changed joins its own copy: a write through that name leaves the shared file. */
		if (!CreateHardLinkW(L"C:\\linked-shared.txt", L"C:\\layer-shared.txt", NULL) || !write_text(L"C:\\linked-shared.txt", "app") ||
			!holds(L"C:\\layer-shared.txt", "app"))
			return 50;
		if (!write_text(L"C:\\layer-shared.txt", "app"))
			return 8;
		if (!DeleteFileW(L"C:\\layer-other.txt"))
			return 9;
		if (!write_text(L"C:\\layer-new.txt", "new"))
			return 10;
		if (!set_level(L"Software\\RavenShared", L"Level", 2) || !set_level(L"Software\\LayerApp", L"Version", 2) ||
			!set_level(L"Software\\LayerMade", L"Made", 1))
			return 11;
		/* It sees what it changed. */
		if (!holds(L"C:\\layer-shared.txt", "app"))
			return 12;
		if (present(L"C:\\layer-other.txt") || !holds(L"C:\\layer-new.txt", "new"))
			return 13;
		if (level_of(L"Software\\RavenShared", L"Level") != 2)
			return 14;
		if (listed() != 5)
			return 15;
		if (level_of(L"Software\\LayerMade", L"Made") != 1)
			return 17;
		/* What it changes through the link is changed where the link points, and the link stays a link. */
		if (!write_text(L"C:\\LayerLinks\\current\\version.txt", "v1b") || !holds(L"C:\\LayerLinks\\v1\\version.txt", "v1b"))
			return 47;
		if (!(GetFileAttributesW(L"C:\\LayerLinks\\current") & FILE_ATTRIBUTE_REPARSE_POINT))
			return 48;
		/* It moves the link to a new version twice, as an updater does: removing a link to a folder that holds files removes the link,
		   by name the first time and through a handle opened on the link itself the second, as std::filesystem::remove does. */
		if (!CreateDirectoryW(L"C:\\LayerLinks\\v2", NULL) || !write_text(L"C:\\LayerLinks\\v2\\version.txt", "v2"))
			return 44;
		for (int round = 0; round < 2; ++round) {
			if (!round && !RemoveDirectoryW(L"C:\\LayerLinks\\current"))
				return 45;
			if (round) {
				HANDLE link = CreateFileW(L"C:\\LayerLinks\\current", DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
					OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
				FILE_DISPOSITION_INFO doomed = {TRUE};
				if (link == INVALID_HANDLE_VALUE || !SetFileInformationByHandle(link, FileDispositionInfo, &doomed, sizeof doomed))
					return 49;
				CloseHandle(link);
			}
			if (!CreateSymbolicLinkW(L"C:\\LayerLinks\\current", round ? L"v2" : L"v1", SYMBOLIC_LINK_FLAG_DIRECTORY))
				return 45;
		}
		if (!holds(L"C:\\LayerLinks\\current\\version.txt", "v2") || !holds(L"C:\\LayerLinks\\v1\\version.txt", "v1b"))
			return 46;
		/* A program it starts takes the identity of its own executable, which belongs to the system. */
		WCHAR command[] = L"C:\\Windows\\layer-check.exe --base";
		return run(command, 16);
	}
	if (option(line, L'b'))
		return check_base();
	if (option(line, L'a'))
		return 0;
	if (option(line, L'h'))
		return level_of(L"Software\\RavenShared", L"Level") == 3 ? 0 : 39;
	if (option(line, L'g'))
		return write_text(L"C:\\LayerGame\\data.txt", "v2") ? 0 : 35;
	if (option(line, L'p')) {
		if (!write_text(L"C:\\layer-shared.txt", "portable") || !write_text(L"C:\\layer-portable.txt", "mine"))
			return 33;
		if (!holds(L"C:\\layer-shared.txt", "portable") || !holds(L"C:\\layer-portable.txt", "mine"))
			return 34;
		if (!set_level(L"Software\\RavenShared", L"Level", 3) || level_of(L"Software\\RavenShared", L"Level") != 3)
			return 41;
		/* Its helper, which nothing installed, sees what it sees. */
		WCHAR helper[] = L"C:\\Tools\\LayerHelper\\layer-helper.exe --helper";
		const int helped = run(helper, 43);
		if (helped)
			return helped;
		WCHAR self[MAX_PATH];
		if (!GetModuleFileNameW(NULL, self, MAX_PATH))
			return 42;
		/* The game it downloads is its own, so what the game changes beside itself is what it sees too. */
		if (!CreateDirectoryW(L"C:\\LayerGame", NULL) ||
			!CopyFileW(self, L"C:\\LayerGame\\layer-game.exe", FALSE) || !write_text(L"C:\\LayerGame\\data.txt", "v1"))
			return 36;
		WCHAR command[] = L"C:\\LayerGame\\layer-game.exe --game";
		const int played = run(command, 37);
		if (played)
			return played;
		return holds(L"C:\\LayerGame\\data.txt", "v2") ? 0 : 38;
	}
	if (option(line, L'f')) {
		if (!holds(L"C:\\layer-shared.txt", "base") || !present(L"C:\\layer-other.txt") || !present(L"C:\\layer-new.txt"))
			return 30;
		if (level_of(L"Software\\RavenShared", L"Level") != 1 || level_of(L"Software\\LayerMade", L"Made") != 1)
			return 31;
		return listed() == 7 ? 0 : 32;
	}
	return 40;
}
