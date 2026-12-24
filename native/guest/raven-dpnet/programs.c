/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: the programs that are registered for lobbies, and those that run. */
#include "lobby.h"

enum { MOST_PLACES = 32 };

typedef struct {
	const WCHAR *value;
	SIZE_T at;
} field;

static const WCHAR all_programs[] = L"Software\\Microsoft\\DirectPlay8\\Applications";
static const field fields[] = {{L"ApplicationName", FIELD_OFFSET(DPL_PROGRAM_DESC, pwszApplicationName)},
	{L"CommandLine", FIELD_OFFSET(DPL_PROGRAM_DESC, pwszCommandLine)}, {L"CurrentDirectory", FIELD_OFFSET(DPL_PROGRAM_DESC, pwszCurrentDirectory)},
	{L"Description", FIELD_OFFSET(DPL_PROGRAM_DESC, pwszDescription)}, {L"ExecutableFilename", FIELD_OFFSET(DPL_PROGRAM_DESC, pwszExecutableFilename)},
	{L"ExecutablePath", FIELD_OFFSET(DPL_PROGRAM_DESC, pwszExecutablePath)}, {L"LauncherFilename", FIELD_OFFSET(DPL_PROGRAM_DESC, pwszLauncherFilename)},
	{L"LauncherPath", FIELD_OFFSET(DPL_PROGRAM_DESC, pwszLauncherPath)}};

/* ---- the registry ---- */

/* Programs of either width are in one list. */
static HKEY open_programs(BOOL writes)
{
	const REGSAM access = KEY_WOW64_32KEY | (writes ? KEY_ALL_ACCESS : KEY_READ);
	HKEY made;
	if (writes)
		return RegCreateKeyExW(HKEY_LOCAL_MACHINE, all_programs, 0, NULL, 0, access, NULL, &made, NULL) ? NULL : made;
	return RegOpenKeyExW(HKEY_LOCAL_MACHINE, all_programs, 0, access, &made) ? NULL : made;
}

HRESULT register_program(const DPL_PROGRAM_DESC *about)
{
	WCHAR name[40];
	HKEY all, one;
	DWORD index;
	LONG failed;
	if (!about || !about->pwszApplicationName || !about->pwszExecutableFilename)
		return DPNERR_INVALIDPOINTER;
	if (about->dwSize != sizeof *about || !StringFromGUID2(&about->guidApplication, name, 40))
		return DPNERR_INVALIDPARAM;
	if (!(all = open_programs(TRUE)))
		return DPNERR_NOTALLOWED;
	failed = RegCreateKeyExW(all, name, 0, NULL, 0, KEY_SET_VALUE | KEY_WOW64_32KEY, NULL, &one, NULL);
	RegCloseKey(all);
	if (failed)
		return DPNERR_NOTALLOWED;
	for (index = 0; index < sizeof fields / sizeof *fields && !failed; ++index) {
		const WCHAR *const text = *(WCHAR *const *)((const BYTE *)about + fields[index].at);
		failed = RegSetValueExW(one, fields[index].value, 0, REG_SZ, (const BYTE *)(text ? text : L""), text ? text_size(text) : sizeof(WCHAR));
	}
	RegCloseKey(one);
	return failed ? DPNERR_NOTALLOWED : DPN_OK;
}

HRESULT forget_program(const GUID *application)
{
	const HKEY all = open_programs(TRUE);
	WCHAR name[40];
	LONG failed;
	if (!all)
		return DPNERR_NOTREGISTERED;
	StringFromGUID2(application, name, 40);
	failed = RegDeleteKeyW(all, name);
	RegCloseKey(all);
	return failed ? DPNERR_NOTREGISTERED : DPN_OK;
}

static WCHAR *read_field(const GUID *application, const WCHAR *value)
{
	const HKEY all = open_programs(FALSE);
	WCHAR name[40], *text = NULL;
	DWORD size = 0;
	StringFromGUID2(application, name, 40);
	if (all && !RegGetValueW(all, name, value, RRF_RT_REG_SZ | RRF_SUBKEY_WOW6432KEY, NULL, NULL, &size) && size > sizeof *text && (text = make_room(size)) &&
		RegGetValueW(all, name, value, RRF_RT_REG_SZ | RRF_SUBKEY_WOW6432KEY, NULL, text, &size)) {
		give_back(text);
		text = NULL;
	}
	if (all)
		RegCloseKey(all);
	return text;
}

/* ---- programs that run ---- */

static void name_place(WCHAR out[MAX_PATH + 40], const WCHAR *before, const WCHAR *file, DWORD index)
{
	WCHAR low[MAX_PATH];
	lstrcpynW(low, file, MAX_PATH);
	CharLowerW(low);
	wsprintfW(out, L"%sdplobby8-%s-%u", before, low, index);
}

static const WCHAR pipes[] = L"\\\\.\\pipe\\";

HRESULT take_place(place *out)
{
	WCHAR path[MAX_PATH], name[MAX_PATH + 40];
	const WCHAR *file = path, *at;
	DWORD index;
	GetModuleFileNameW(NULL, path, MAX_PATH);
	path[MAX_PATH - 1] = 0;
	for (at = path; *at; ++at)
		if (*at == '\\')
			file = at + 1;
	for (index = 0; index < MOST_PLACES; ++index) {
		name_place(name, L"", file, index);
		out->waits = CreateEventW(NULL, TRUE, FALSE, name);
		if (out->waits && GetLastError() != ERROR_ALREADY_EXISTS) {
			name_place(out->pipe, pipes, file, index);
			return DPN_OK;
		}
		if (out->waits)
			CloseHandle(out->waits);
	}
	out->waits = NULL;
	return DPNERR_GENERIC;
}

/* Counts the programs of a file, and names the pipe of one that waits. */
static void look(const WCHAR *file, DWORD *running, DWORD *waiting, WCHAR *pipe)
{
	WCHAR name[MAX_PATH + 40];
	DWORD index;
	*running = *waiting = 0;
	for (index = 0; file && index < MOST_PLACES; ++index) {
		HANDLE one;
		name_place(name, L"", file, index);
		if (!(one = OpenEventW(SYNCHRONIZE, FALSE, name)))
			continue;
		++*running;
		if (WaitForSingleObject(one, 0) == WAIT_OBJECT_0) {
			if (pipe && !*waiting)
				name_place(pipe, pipes, file, index);
			++*waiting;
		}
		CloseHandle(one);
	}
}

BOOL find_waiting(const GUID *application, WCHAR pipe[MAX_PATH + 40])
{
	WCHAR *const file = read_field(application, L"ExecutableFilename");
	DWORD running, waiting;
	look(file, &running, &waiting, pipe);
	give_back(file);
	return waiting != 0;
}

void pipe_of_process(DWORD process, WCHAR pipe[MAX_PATH + 40]) { wsprintfW(pipe, L"%sdplobby8-process-%u", pipes, process); }

/* ---- the list ---- */

typedef struct {
	const GUID *only;
	DPL_APPLICATION_INFO *out;
	WCHAR *text;
	DWORD count, size;
} listing;

static void list_all(listing *self)
{
	const HKEY all = open_programs(FALSE);
	WCHAR name[40];
	DWORD index = 0, length = 40;
	GUID application;
	while (all && !RegEnumKeyExW(all, index++, name, &length, NULL, NULL, NULL, NULL)) {
		length = 40;
		if (FAILED(CLSIDFromString(name, &application)) || (self->only && !same(self->only, &application)))
			continue;
		WCHAR *const shown = read_field(&application, L"ApplicationName");
		const DWORD size = shown ? text_size(shown) : sizeof(WCHAR);
		if (self->out) {
			DPL_APPLICATION_INFO *const at = self->out + self->count;
			WCHAR *const file = read_field(&application, L"ExecutableFilename");
			*at = (DPL_APPLICATION_INFO){.guidApplication = application, .pwszApplicationName = self->text};
			memcpy(self->text, shown ? shown : L"", size);
			self->text += size / sizeof *self->text;
			look(file, &at->dwNumRunning, &at->dwNumWaiting, NULL);
			give_back(file);
		}
		give_back(shown);
		++self->count;
		self->size += sizeof *self->out + size;
	}
	if (all)
		RegCloseKey(all);
}

HRESULT list_programs(const GUID *application, void *out, DWORD *size, DWORD *count)
{
	listing measured = {.only = application}, made = {.only = application, .out = out};
	if (!size || !count || (*size && !out))
		return DPNERR_INVALIDPOINTER;
	list_all(&measured);
	if (application && !measured.count)
		return DPNERR_NOTREGISTERED;
	*count = measured.count;
	if (*size < measured.size) {
		*size = measured.size;
		return DPNERR_BUFFERTOOSMALL;
	}
	*size = measured.size;
	made.text = (WCHAR *)((DPL_APPLICATION_INFO *)out + measured.count);
	if (measured.count)
		list_all(&made);
	return DPN_OK;
}

/* ---- starting ---- */

HRESULT start_program(const GUID *application, PROCESS_INFORMATION *out, BOOL *launcher)
{
	STARTUPINFOW about = {.cb = sizeof about};
	WCHAR *file = read_field(application, L"LauncherFilename"), *path, *options, *folder, *line = NULL;
	BOOL started = FALSE;
	*launcher = file != NULL;
	path = read_field(application, file ? L"LauncherPath" : L"ExecutablePath");
	if (!file)
		file = read_field(application, L"ExecutableFilename");
	options = read_field(application, L"CommandLine");
	folder = read_field(application, L"CurrentDirectory");
	if (file && (line = make_room(text_size(path) + text_size(file) + text_size(options) + 8 * sizeof *line))) {
		wsprintfW(line, L"\"");
		if (path) {
			lstrcatW(line, path);
			if (path[lstrlenW(path) - 1] != '\\')
				lstrcatW(line, L"\\");
		}
		lstrcatW(line, file);
		lstrcatW(line, L"\" ");
		if (options)
			lstrcatW(line, options);
		started = CreateProcessW(NULL, line, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, folder, &about, out);
	}
	give_back(line);
	give_back(folder);
	give_back(options);
	give_back(path);
	give_back(file);
	return started ? DPN_OK : *launcher || line ? DPNERR_CANTLAUNCHAPPLICATION : DPNERR_NOTREGISTERED;
}
