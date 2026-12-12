#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* A game's view of steamclient64.dll, as steam_api64.dll uses it: loaded from the path Steam's registry names, its interfaces called through
 * Microsoft's vtable layout (overloads in reverse order, a class returned through a hidden pointer), floats and doubles, strings in and
 * out, and a callback and a call result in the Windows layout. Behind it, the runtime calls a stand-in for Steam's Linux client. */
typedef void *(*create_function)(const char *, int *);
typedef UINT64 *(*steam_id_method)(void *, UINT64 *);
typedef BOOLEAN (*folder_method)(void *, char *, int);
typedef void *(*pipe_method)(void *);
typedef const char *(*name_method)(void *);
typedef BOOLEAN (*stat_int_method)(void *, const char *, int);
typedef BOOLEAN (*stat_float_method)(void *, const char *, float);
typedef BOOLEAN (*rate_method)(void *, const char *, float, double);
typedef BOOLEAN (*result_method)(void *, UINT64, void *, int, int, BOOLEAN *);
typedef BOOLEAN (*entry_method)(void *, UINT64, int, void *, INT32 *, int);
typedef BOOLEAN (*release_method)(void *, int);
typedef UINT32 (*install_dir_method)(void *, UINT32, char *, UINT32);
typedef UINT32 (*screenshot_method)(void *, const char *, const char *, int, int);

struct object {
	void **vtable;
};

struct callback_message {
	int user, id;
	void *data;
	int size;
};

/* LeaderboardScoreUploaded_t and SteamAPICallCompleted_t as Windows lays them out. */
struct score_uploaded {
	UINT8 success;
	UINT64 board;
	INT32 score;
	UINT8 changed;
	INT32 rank_new, rank_old;
};

struct leaderboard_entry {
	UINT64 user;
	INT32 rank, score, details;
	UINT64 content;
};

struct call_completed {
	UINT64 call;
	INT32 id;
	UINT32 size;
};

/* A section named as Steam's DRM names its own marks this program a Steam game for the runtime. */
__attribute__((section(".bind"), used)) static const char steam_mark[] = "bind";

#define METHOD(self, slot, type) ((type)((struct object *)(self))->vtable[slot])

static int check_score(const struct score_uploaded *score)
{
	return score->success == 1 && score->board == 0x1122334455667788ull && score->score == -5 && score->changed == 1 && score->rank_new == 10 &&
		score->rank_old == 20;
}

/* The test's mode: the last word of the command line. */
static const char *mode(void)
{
	const char *line = GetCommandLineA(), *last = line;
	for (; *line; ++line)
		if (*line == ' ')
			last = line + 1;
	return last;
}

int raven_entry(void)
{
	/* The runtime stands this process for the running Steam (the test's steam.pid names pid 1) and names Steam's own client, which it put
	 * where Proton puts it. */
	DWORD pid = 0, size = sizeof pid;
	char path[MAX_PATH];
	DWORD length = sizeof path;
	if (RegGetValueA(HKEY_CURRENT_USER, "Software\\Valve\\Steam\\ActiveProcess", "pid", RRF_RT_REG_DWORD, NULL, &pid, &size) ||
		pid != GetCurrentProcessId())
		return 18;
	if (RegGetValueA(HKEY_CURRENT_USER, "Software\\Valve\\Steam\\ActiveProcess", "SteamClientDll64", RRF_RT_REG_SZ, NULL, path, &length) ||
		lstrcmpiA(path, "C:\\Program Files (x86)\\Steam\\steamclient64.dll"))
		return 19;
	/* A client the runtime did not put there is named as it is; the test checks the runtime left the file alone. */
	const char *test = mode();
	if (!lstrcmpA(test, "foreign"))
		return 0;
	/* The client is refused, not handed back with its imports unbound, when the bridge started before it or its exports leave no room for
	 * the bridge's jumps. */
	if (!lstrcmpA(test, "started-first") && !LoadLibraryA("raven-steamclient.dll"))
		return 22;
	if (!lstrcmpA(test, "started-first") || !lstrcmpA(test, "refused"))
		return LoadLibraryA(path) || GetLastError() != ERROR_MOD_NOT_FOUND || GetModuleHandleA("steamclient64.dll") ? 23 : 0;
	/* The program's own steamclient64.dll (steam-own beside it) stays as it is when the bridge loads: only Steam's client is redirected. */
	if (!lstrcmpA(test, "own")) {
		char own[MAX_PATH + 32];
		DWORD end = GetModuleFileNameA(NULL, own, MAX_PATH);
		while (end && own[end - 1] != '\\')
			--end;
		for (const char *name = "steam-own\\steamclient64.dll"; (own[end++] = *name++);)
			;
		const BYTE *export = (const BYTE *)GetProcAddress(LoadLibraryA(own), "CreateInterface");
		return !export || !LoadLibraryA("raven-steamclient.dll") || (export[0] == 0x48 && export[1] == 0xb8) ? 28 : 0;
	}
	/* That client is mapped and never started (its entry point refuses), and its exports reach the bridge. */
	HMODULE library = LoadLibraryA(path);
	if (!library || !GetModuleHandleA("raven-steamclient.dll"))
		return 1;
	/* Steam's client reads the program's app id as it loads, whichever export loads it: here Steam_GetAPICallResult. */
	BOOLEAN (*call_result)(int, UINT64, void *, int, int, BOOLEAN *) = (void *)GetProcAddress(library, "Steam_GetAPICallResult");
	BOOLEAN failed = FALSE;
	if (!call_result || !SetEnvironmentVariableA("SteamAppId", "489830"))
		return 27;
	call_result(0, 0, NULL, 0, 0, &failed);
	create_function create = (create_function)GetProcAddress(library, "CreateInterface");
	int code = -1;
	if (!create || create("SteamClient999", &code) || code != 1)
		return 2;
	void *client = create("SteamClient020", &code);
	if (!client || code)
		return 3;
	int pipe = (int)(INT_PTR)METHOD(client, 0, pipe_method)(client);
	int user = ((int (*)(void *, int))((struct object *)client)->vtable[2])(client, pipe);
	if (pipe != 7 || user != 3)
		return 4;
	typedef void *(*user_interface)(void *, int, int, const char *);
	void *steam_user = METHOD(client, 5, user_interface)(client, user, pipe, "SteamUser021");
	void *friends = METHOD(client, 8, user_interface)(client, user, pipe, "SteamFriends017");
	void *stats = METHOD(client, 13, user_interface)(client, user, pipe, "STEAMUSERSTATS_INTERFACE_VERSION012");
	void *utils = ((void *(*)(void *, int, const char *))((struct object *)client)->vtable[9])(client, pipe, "SteamUtils010");
	if (!steam_user || !friends || !stats || !utils || METHOD(client, 5, user_interface)(client, user, pipe, "SteamUser021") != steam_user)
		return 5;
	if (!lstrcmpA(test, "cache-child"))
		return 0;
	if (METHOD(client, 5, user_interface)(client, user, pipe, "SteamUser020"))
		return 6;

	UINT64 id = 0;
	if (METHOD(steam_user, 2, steam_id_method)(steam_user, &id) != &id || id != 0x0110000100000001ull)
		return 7;
	char folder[32];
	/* Steam's Linux path reaches the program as a DOS path. */
	if (!METHOD(steam_user, 6, folder_method)(steam_user, folder, sizeof folder) || lstrcmpA(folder, "Z:\\fake\\userdata"))
		return 8;
	if (METHOD(steam_user, 6, folder_method)(steam_user, folder, 8))
		return 9;
	const char *name = METHOD(friends, 0, name_method)(friends);
	if (!name || lstrcmpA(name, "Raven Tester") || METHOD(friends, 0, name_method)(friends) != name)
		return 10;
	/* SetStat(const char *, float) comes before SetStat(const char *, int32) in Microsoft's vtable. */
	if (!METHOD(stats, 3, stat_float_method)(stats, "distance", 1.5f) || !METHOD(stats, 4, stat_int_method)(stats, "kills", 42))
		return 11;
	if (!METHOD(stats, 5, rate_method)(stats, "rate", 2.0f, 0.25))
		return 12;
	/* LeaderboardEntry_t in the Windows layout, with the four bytes before m_hUGC that Linux leaves out, and an array of details. */
	struct leaderboard_entry entry = {0};
	INT32 details[3] = {0};
	if (!METHOD(stats, 30, entry_method)(stats, 99, 0, &entry, details, 3) || entry.user != 5 || entry.rank != 1 || entry.score != 300 ||
		entry.details != 3 || entry.content != 0xabcdef || details[0] != 7 || details[1] != 8 || details[2] != 9)
		return 20;

	BOOLEAN (*get_callback)(int, struct callback_message *, int *) = (void *)GetProcAddress(library, "Steam_BGetCallback");
	BOOLEAN (*free_callback)(int) = (void *)GetProcAddress(library, "Steam_FreeLastCallback");
	struct callback_message message = {0};
	int unused;
	if (!get_callback || !free_callback || !call_result || !get_callback(pipe, &message, &unused))
		return 13;
	const struct call_completed *completed = message.data;
	if (message.user != 3 || message.id != 703 || message.size != sizeof *completed || completed->call != 77 || completed->id != 1106 ||
		completed->size != sizeof(struct score_uploaded))
		return 14;
	if (!free_callback(pipe) || get_callback(pipe, &message, &unused))
		return 15;
	struct score_uploaded score = {0};
	failed = TRUE;
	if (!call_result(pipe, 77, &score, sizeof score, 1106, &failed) || failed || !check_score(&score))
		return 16;
	struct score_uploaded again = {0};
	failed = TRUE;
	if (!METHOD(utils, 13, result_method)(utils, 77, &again, sizeof again, 1106, &failed) || failed || !check_score(&again))
		return 17;
	/* GetAppInstallDir counts the bytes it copied of the DOS path, which is longer than Steam's. */
	void *apps = METHOD(client, 15, user_interface)(client, user, pipe, "STEAMAPPS_INTERFACE_VERSION008");
	if (!apps || METHOD(apps, 18, install_dir_method)(apps, 489830, folder, 19) != 19 || lstrcmpA(folder, "Z:\\fake\\common\\Gam") ||
		METHOD(apps, 18, install_dir_method)(apps, 489830, folder, sizeof folder) != 20 || lstrcmpA(folder, "Z:\\fake\\common\\Game"))
		return 24;
	/* A program's path reaches Steam as the host's path; one Raven cannot resolve, or that leads where the runtime cannot read (C:\\escape,
	 * a link the escape test puts in the prefix), reaches it empty, since Steam reads outside the sandbox. */
	void *screenshots = METHOD(client, 18, user_interface)(client, user, pipe, "STEAMSCREENSHOTS_INTERFACE_VERSION003");
	CloseHandle(CreateFileA("C:\\shot.jpg", GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL));
	if (!screenshots || METHOD(screenshots, 1, screenshot_method)(screenshots, "C:\\shot.jpg", "//etc/passwd", 4, 3) != 5 ||
		(!lstrcmpA(test, "escape") && METHOD(screenshots, 1, screenshot_method)(screenshots, "C:\\shot.jpg", "C:\\escape", 4, 3) != 5))
		return 25;
	/* After DestroyAllInterfaces the runtime calls only the client of the objects it handed out; one asked for again serves. */
	((void (*)(void *))((struct object *)client)->vtable[41])(client);
	if (METHOD(friends, 0, name_method)(friends) || METHOD(client, 8, user_interface)(client, user, pipe, "SteamFriends017") != friends ||
		!METHOD(friends, 0, name_method)(friends))
		return 26;
	/* The objects of a released pipe are gone: the runtime no longer calls them. */
	if (!METHOD(client, 1, release_method)(client, pipe) || METHOD(friends, 0, name_method)(friends))
		return 21;
	/* A child inherits the confinement. The stand-in checks both shader cache paths again after the child connects. */
	if (!lstrcmpA(test, "escape")) {
		char command[] = "steam-client.exe cache-child";
		STARTUPINFOA startup = {sizeof startup};
		PROCESS_INFORMATION process;
		length = GetModuleFileNameA(NULL, path, MAX_PATH);
		if (!length || length >= MAX_PATH || !CreateProcessA(path, command, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process))
			return 29;
		CloseHandle(process.hThread);
		DWORD code;
		const BOOL exited = WaitForSingleObject(process.hProcess, 15000) == WAIT_OBJECT_0 && GetExitCodeProcess(process.hProcess, &code);
		CloseHandle(process.hProcess);
		if (!exited || code)
			return 30;
	}
	return 0;
}
