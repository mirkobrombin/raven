/* A stand-in for Steam's Linux steamclient.so, for the test of the bridge behind steamclient64.dll: CreateInterface and a few methods of
 * the interfaces, at their slots in GCC's vtables, which check what they are given and answer known values. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct object {
	void *const *vtable;
};

struct callback_message {
	int32_t user, id;
	uint8_t *data;
	int32_t size;
};

/* LeaderboardScoreUploaded_t as Linux lays it out: packed to four bytes. */
#pragma pack(push, 4)
struct score_uploaded {
	uint8_t success;
	uint64_t board;
	int32_t score;
	uint8_t changed;
	int32_t rank_new, rank_old;
};
/* SteamAPICallCompleted_t */
struct call_completed {
	uint64_t call;
	int32_t id;
	uint32_t size;
};
/* LeaderboardEntry_t */
struct leaderboard_entry {
	uint64_t user;
	int32_t rank, score, details;
	uint64_t content;
};
#pragma pack(pop)
_Static_assert(sizeof(struct score_uploaded) == 28 && sizeof(struct leaderboard_entry) == 28, "the Linux layout");

enum { pipe_handle = 7, user_handle = 3, call_handle = 77, score_uploaded_id = 1106 };

static struct object client, user, friends, utils, stats, apps, screenshots;

static int32_t create_pipe(void *self) { return pipe_handle; }
static bool release_pipe(void *self, int32_t pipe) { return pipe == pipe_handle; }

static bool cache_paths_match(void)
{
	const char *nvidia = getenv("__GL_SHADER_DISK_CACHE_PATH");
	const char *mesa = getenv("MESA_SHADER_CACHE_DIR");
	const char *expected = getenv("RAVEN_TEST_MESA_CACHE");
	return nvidia && !strcmp(nvidia, getenv("RAVEN_TEST_STEAM_CACHE")) && mesa && expected && !strcmp(mesa, expected);
}

/* Steam selects its own shader caches when it connects the user. The next call must see both original paths. */
static int32_t connect_user(void *self, int32_t pipe)
{
	if (pipe != pipe_handle)
		return 0;
	if (getenv("RAVEN_TEST_STEAM_CACHE") && (!cache_paths_match() || setenv("__GL_SHADER_DISK_CACHE_PATH", "/fake/steam-cache", 1) ||
			setenv("MESA_SHADER_CACHE_DIR", "/fake/steam-cache", 1)))
		return 0;
	return user_handle;
}

static void *user_interface(void *self, int32_t handle, int32_t pipe, const char *version, const char *wanted, struct object *object)
{
	if (getenv("RAVEN_TEST_STEAM_CACHE") && !cache_paths_match())
		return NULL;
	return handle == user_handle && pipe == pipe_handle && !strcmp(version, wanted) ? object : NULL;
}

static void *get_user(void *self, int32_t handle, int32_t pipe, const char *version) { return user_interface(self, handle, pipe, version, "SteamUser021", &user); }
static void *get_friends(void *self, int32_t handle, int32_t pipe, const char *version) { return user_interface(self, handle, pipe, version, "SteamFriends017", &friends); }
static void *get_stats(void *self, int32_t handle, int32_t pipe, const char *version) { return user_interface(self, handle, pipe, version, "STEAMUSERSTATS_INTERFACE_VERSION012", &stats); }
static void *get_apps(void *self, int32_t handle, int32_t pipe, const char *version) { return user_interface(self, handle, pipe, version, "STEAMAPPS_INTERFACE_VERSION008", &apps); }
static void *get_screenshots(void *self, int32_t handle, int32_t pipe, const char *version) { return user_interface(self, handle, pipe, version, "STEAMSCREENSHOTS_INTERFACE_VERSION003", &screenshots); }
static void destroy_all(void *self) {}
static void *get_utils(void *self, int32_t pipe, const char *version) { return pipe == pipe_handle && !strcmp(version, "SteamUtils010") ? &utils : NULL; }

static uint64_t steam_id(void *self) { return 0x0110000100000001ull; }

static bool data_folder(void *self, char *buffer, int32_t size)
{
	if (size < 16)
		return false;
	snprintf(buffer, size, "/fake/userdata");
	return true;
}

/* Steam's path fits the buffer; the program's DOS path for it does not. */
static uint32_t install_dir(void *self, uint32_t app, char *folder, uint32_t size)
{
	if (app != 489830 || size < 18)
		return 0;
	snprintf(folder, size, "/fake/common/Game");
	return 18;
}

/* The host's path of the program's screenshot, and nothing for a path the program cannot reach. */
static uint32_t add_screenshot(void *self, const char *file, const char *thumbnail, int32_t width, int32_t height)
{
	const char *shot = strstr(file, "/drive_c/shot.jpg");
	return file[0] == '/' && shot && !shot[17] && !*thumbnail && width == 4 && height == 3 ? 5 : 0;
}

static const char *persona_name(void *self) { return "Raven Tester"; }
static bool set_stat_int(void *self, const char *name, int32_t value) { return !strcmp(name, "kills") && value == 42; }
static bool set_stat_float(void *self, const char *name, float value) { return !strcmp(name, "distance") && value == 1.5f; }
static bool update_rate(void *self, const char *name, float count, double length) { return !strcmp(name, "rate") && count == 2.0f && length == 0.25; }

static bool downloaded_entry(void *self, uint64_t entries, int32_t index, struct leaderboard_entry *entry, int32_t *details, int32_t count)
{
	if (entries != 99 || index || count != 3)
		return false;
	*entry = (struct leaderboard_entry){5, 1, 300, 3, 0xabcdef};
	for (int at = 0; at < count; ++at)
		details[at] = 7 + at;
	return true;
}

static bool call_result(uint64_t call, void *data, int size, int id, bool *failed)
{
	const struct score_uploaded result = {1, 0x1122334455667788ull, -5, 1, 10, 20};
	if (call != call_handle || id != score_uploaded_id || size != sizeof result)
		return false;
	memcpy(data, &result, sizeof result);
	*failed = false;
	return true;
}

static bool utils_call_result(void *self, uint64_t call, void *data, int size, int id, bool *failed) { return call_result(call, data, size, id, failed); }

static void *const client_vtable[42] = {[0] = create_pipe, [1] = release_pipe, [2] = connect_user, [5] = get_user, [8] = get_friends, [9] = get_utils, [13] = get_stats,
	[15] = get_apps, [18] = get_screenshots, [41] = destroy_all};
static void *const user_vtable[32] = {[2] = steam_id, [6] = data_folder};
static void *const friends_vtable[80] = {[0] = persona_name};
static void *const utils_vtable[39] = {[13] = utils_call_result};
static void *const stats_vtable[45] = {[3] = set_stat_int, [4] = set_stat_float, [5] = update_rate, [30] = downloaded_entry};
static void *const apps_vtable[32] = {[18] = install_dir};
static void *const screenshots_vtable[9] = {[1] = add_screenshot};
static struct object client = {client_vtable}, user = {user_vtable}, friends = {friends_vtable}, utils = {utils_vtable}, stats = {stats_vtable},
	apps = {apps_vtable}, screenshots = {screenshots_vtable};

static int callbacks_left = 1;
static struct call_completed completed = {call_handle, score_uploaded_id, sizeof(struct score_uploaded)};

/* Steam's client reads the app id from the environment as it loads. */
static char app_id[16];

__attribute__((constructor)) static void read_app_id(void)
{
	const char *value = getenv("SteamAppId");
	snprintf(app_id, sizeof app_id, "%s", value ? value : "");
}

void *CreateInterface(const char *version, int *code)
{
	return strcmp(version, "SteamClient020") || strcmp(app_id, "489830") ? NULL : &client;
}

bool Steam_BGetCallback(int32_t pipe, struct callback_message *message, int32_t *unused)
{
	if (pipe != pipe_handle || !callbacks_left)
		return false;
	--callbacks_left;
	*message = (struct callback_message){user_handle, 703, (uint8_t *)&completed, sizeof completed};
	return true;
}

bool Steam_FreeLastCallback(int32_t pipe) { return pipe == pipe_handle; }
bool Steam_GetAPICallResult(int32_t pipe, uint64_t call, void *data, int size, int id, bool *failed) { return pipe == pipe_handle && call_result(call, data, size, id, failed); }
void Steam_ReleaseThreadLocalMemory(int exiting) {}
bool Steam_IsKnownInterface(const char *version) { return !strcmp(version, "SteamClient020"); }
void Steam_NotifyMissingInterface(int32_t pipe, const char *version) {}
