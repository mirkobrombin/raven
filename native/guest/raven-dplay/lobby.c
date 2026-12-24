/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dplayx component: IDirectPlayLobby to IDirectPlayLobby3, which start games and tell them which session to join. */
#include "lobby.h"

static const WCHAR applications[] = L"Software\\Microsoft\\DirectPlay\\Applications";

typedef struct lobby lobby;
typedef struct {
	IDirectPlayLobby3 face;
	lobby *owner;
	BOOL narrow;
} lobby_door;

typedef struct game {
	struct game *next;
	DWORD id;
	link *shares;
	/* `waits` for its end, and `passes` the event of its messages on. */
	HANDLE process, waits, passes;
} game;

struct lobby {
	lobby_door doors[2];
	LONG references;
	CRITICAL_SECTION lock;
	game *games;
};

static lobby_door *of_door(IDirectPlayLobby3 *self) { return CONTAINING_RECORD(self, lobby_door, face); }
static lobby *owner_of(IDirectPlayLobby3 *self) { return of_door(self)->owner; }

/* What this process shares with the lobby that started it, or that will find it. */
static link *own_link;
static HANDLE own_event;

static link *link_of_process(BOOL make)
{
	link *found = own_link, *made;
	if (found)
		return found;
	made = make ? make_link(GetCurrentProcessId()) : open_link(GetCurrentProcessId());
	if (!made)
		return NULL;
	if ((found = InterlockedCompareExchangePointer((void **)&own_link, made, NULL))) {
		close_link(made);
		return found;
	}
	return made;
}

/* ---- identity ---- */

static ULONG reference_lobby(lobby *self) { return InterlockedIncrement(&self->references); }

static void end_game(game *self)
{
	if (self->waits)
		UnregisterWaitEx(self->waits, INVALID_HANDLE_VALUE);
	if (self->passes)
		UnregisterWaitEx(self->passes, INVALID_HANDLE_VALUE);
	CloseHandle(self->process);
	close_link(self->shares);
	give_back(self);
}

static ULONG release_lobby(lobby *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (left)
		return left;
	while (self->games) {
		game *const one = self->games;
		self->games = one->next;
		end_game(one);
	}
	DeleteCriticalSection(&self->lock);
	give_back(self);
	return 0;
}

static HRESULT query_lobby(lobby *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (same(iid, &IID_IUnknown) || same(iid, &IID_IDirectPlayLobby) || same(iid, &IID_IDirectPlayLobby2) || same(iid, &IID_IDirectPlayLobby3))
		*out = &self->doors[FALSE].face;
	else if (same(iid, &IID_IDirectPlayLobbyA) || same(iid, &IID_IDirectPlayLobby2A) || same(iid, &IID_IDirectPlayLobby3A))
		*out = &self->doors[TRUE].face;
	else {
		*out = NULL;
		return E_NOINTERFACE;
	}
	reference_lobby(self);
	return S_OK;
}

static HRESULT WINAPI lobby_query(IDirectPlayLobby3 *self, REFIID iid, void **out) { return query_lobby(owner_of(self), iid, out); }
static ULONG WINAPI lobby_reference(IDirectPlayLobby3 *self) { return reference_lobby(owner_of(self)); }
static ULONG WINAPI lobby_release(IDirectPlayLobby3 *self) { return release_lobby(owner_of(self)); }

/* ---- addresses ---- */

static HRESULT WINAPI lobby_address(IDirectPlayLobby3 *self, REFGUID provider, REFGUID type, LPCVOID data, DWORD size, LPVOID out, LPDWORD out_size)
{
	const DPCOMPOUNDADDRESSELEMENT parts[] = {{DPAID_ServiceProvider, sizeof(GUID), (void *)provider}, {*type, size, (void *)data}};
	(void)self;
	return provider && data && out_size ? write_address(parts, 2, out, out_size) : DPERR_INVALIDPARAMS;
}

static HRESULT WINAPI lobby_compound(IDirectPlayLobby3 *self, LPCDPCOMPOUNDADDRESSELEMENT parts, DWORD count, LPVOID out, LPDWORD size)
{
	(void)self;
	return parts && count && size ? write_address(parts, count, out, size) : DPERR_INVALIDPARAMS;
}

static HRESULT WINAPI lobby_walk(IDirectPlayLobby3 *self, LPDPENUMADDRESSCALLBACK each, LPCVOID address, DWORD size, LPVOID context)
{
	(void)self;
	return each && address ? walk_address(address, size, each, context) : DPERR_INVALIDPARAMS;
}

static HRESULT WINAPI lobby_types(IDirectPlayLobby3 *self, LPDPLENUMADDRESSTYPESCALLBACK each, REFGUID provider, LPVOID context, DWORD flags)
{
	(void)self;
	if (!each || !provider)
		return DPERR_INVALIDPARAMS;
	if (flags)
		return DPERR_INVALIDFLAGS;
	if (!same(provider, &DPSPGUID_TCPIP))
		return DPERR_NOSERVICEPROVIDER;
	each(&DPAID_INet, context, 0);
	return DP_OK;
}

/* ---- the applications that installers registered ---- */

static WCHAR *read_value(HKEY key, const WCHAR *name)
{
	DWORD size = 0, kind;
	WCHAR *made;
	if (RegQueryValueExW(key, name, NULL, &kind, NULL, &size) || (kind != REG_SZ && kind != REG_EXPAND_SZ) || !(made = make_room(size + sizeof *made)))
		return NULL;
	if (!RegQueryValueExW(key, name, NULL, &kind, (BYTE *)made, &size))
		return made;
	give_back(made);
	return NULL;
}

/* Goes on with the next one from `index`, and gives its key and its name. */
static HKEY next_application(DWORD *index, WCHAR name[256], GUID *identity)
{
	HKEY all, one = NULL;
	if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, applications, 0, KEY_READ, &all))
		return NULL;
	while (!one) {
		DWORD size = 256;
		WCHAR *text;
		if (RegEnumKeyExW(all, (*index)++, name, &size, NULL, NULL, NULL, NULL))
			break;
		if (RegOpenKeyExW(all, name, 0, KEY_READ, &one)) {
			one = NULL;
			continue;
		}
		text = read_value(one, L"Guid");
		if (!text || FAILED(CLSIDFromString(text, identity))) {
			RegCloseKey(one);
			one = NULL;
		}
		give_back(text);
	}
	RegCloseKey(all);
	return one;
}

static HRESULT WINAPI lobby_applications(IDirectPlayLobby3 *self, LPDPLENUMLOCALAPPLICATIONSCALLBACK each, LPVOID context, DWORD flags)
{
	const BOOL narrow = of_door(self)->narrow;
	DPLAPPINFO about = {sizeof about};
	WCHAR name[256];
	char text[512];
	DWORD index = 0;
	HKEY key;
	if (!each)
		return DPERR_INVALIDPARAMS;
	if (flags)
		return DPERR_INVALIDFLAGS;
	while ((key = next_application(&index, name, &about.guidApplication))) {
		RegCloseKey(key);
		WideCharToMultiByte(CP_ACP, 0, name, -1, text, sizeof text, NULL, NULL);
		if (narrow)
			about.lpszAppNameA = text;
		else
			about.lpszAppName = name;
		if (!each(&about, context, 0))
			break;
	}
	return DP_OK;
}

static HRESULT set_value(HKEY key, const WCHAR *name, const WCHAR *text)
{
	return !text || !RegSetValueExW(key, name, 0, REG_SZ, (const BYTE *)text, (lstrlenW(text) + 1) * sizeof *text) ? DP_OK : DPERR_GENERIC;
}

static BOOL fits_in_key(const WCHAR *name)
{
	while (*name && *name != L'\\')
		++name;
	return !*name;
}

static HRESULT WINAPI lobby_register(IDirectPlayLobby3 *self, DWORD flags, LPDPAPPLICATIONDESC about)
{
	static const WCHAR *const names[5] = {L"", L"File", L"CommandLine", L"Path", L"CurrentDirectory"};
	const BOOL narrow = of_door(self)->narrow;
	WCHAR *texts[6] = {0}, identity[40], path[512];
	HRESULT status = DP_OK;
	HKEY key;
	int index;
	if (flags)
		return DPERR_INVALIDFLAGS;
	if (!about || about->dwSize < sizeof *about || !about->lpszApplicationName || !about->lpszFilename || same(&about->guidApplication, &GUID_NULL))
		return DPERR_INVALIDPARAMS;
	texts[0] = widen(about->lpszApplicationName, narrow);
	texts[1] = widen(about->lpszFilename, narrow);
	texts[2] = widen(about->lpszCommandLine, narrow);
	texts[3] = widen(about->lpszPath, narrow);
	texts[4] = widen(about->lpszCurrentDirectory, narrow);
	texts[5] = about->lpszDescriptionW ? widen(about->lpszDescriptionW, FALSE) : widen(about->lpszDescriptionA, TRUE);
	StringFromGUID2(&about->guidApplication, identity, ARRAYSIZE(identity));
	if (!texts[0] || lstrlenW(texts[0]) > 255 || !fits_in_key(texts[0]))
		status = DPERR_INVALIDPARAMS;
	else {
		wsprintfW(path, L"%s\\%s", applications, texts[0]);
		status = RegCreateKeyExW(HKEY_LOCAL_MACHINE, path, 0, NULL, 0, KEY_WRITE, NULL, &key, NULL) ? DPERR_GENERIC : DP_OK;
	}
	if (SUCCEEDED(status)) {
		status = set_value(key, L"Guid", identity);
		for (index = 1; index < 5 && SUCCEEDED(status); ++index)
			status = set_value(key, names[index], texts[index]);
		if (SUCCEEDED(status))
			status = set_value(key, L"Description", texts[5]);
		RegCloseKey(key);
	}
	for (index = 0; index < 6; ++index)
		give_back(texts[index]);
	return status;
}

static HRESULT WINAPI lobby_unregister(IDirectPlayLobby3 *self, DWORD flags, REFGUID identity)
{
	WCHAR name[256], path[512];
	DWORD index = 0;
	GUID one;
	HKEY key;
	(void)self;
	if (flags)
		return DPERR_INVALIDFLAGS;
	while ((key = next_application(&index, name, &one))) {
		RegCloseKey(key);
		if (!same(&one, identity))
			continue;
		wsprintfW(path, L"%s\\%s", applications, name);
		return RegDeleteTreeW(HKEY_LOCAL_MACHINE, path) ? DPERR_GENERIC : DP_OK;
	}
	return DPERR_NOTREGISTERED;
}

/* ---- the games it started ---- */

static game *game_of(lobby *self, DWORD id)
{
	game *one;
	for (one = self->games; one && one->id != id; one = one->next)
		;
	return one;
}

/* A game that ends says so to the lobby like a message of its own. */
static void CALLBACK game_ended(void *context, BOOLEAN timed_out)
{
	const DPLMSG_GENERIC message = {DPLSYS_APPTERMINATED};
	game *const self = context;
	(void)timed_out;
	send_up(self->shares, TRUE, DPLMSG_SYSTEM, &message, sizeof message);
}

/* The event of a program is set by a thread of the pool whenever the shared one is. */
static void CALLBACK pass_event_on(void *context, BOOLEAN timed_out)
{
	(void)timed_out;
	SetEvent(context);
}

static HRESULT pass_events(HANDLE *kept, HANDLE from, HANDLE to)
{
	HANDLE made = NULL, old;
	if (to && !RegisterWaitForSingleObject(&made, from, pass_event_on, to, INFINITE, WT_EXECUTEDEFAULT))
		return DPERR_GENERIC;
	if ((old = InterlockedExchangePointer(kept, made)))
		UnregisterWaitEx(old, INVALID_HANDLE_VALUE);
	return DP_OK;
}

static HRESULT start_game(HKEY key, STARTUPINFOW *look, PROCESS_INFORMATION *out)
{
	WCHAR *const file = read_value(key, L"File"), *const line = read_value(key, L"CommandLine"), *const path = read_value(key, L"Path");
	WCHAR *const folder = read_value(key, L"CurrentDirectory"), *whole;
	HRESULT status = DPERR_CANTCREATEPROCESS;
	DWORD size = 8;
	if (file)
		size += lstrlenW(file) + (path ? lstrlenW(path) : 0) + (line ? lstrlenW(line) : 0);
	if (file && (whole = make_room(size * sizeof *whole))) {
		const int length = path ? lstrlenW(path) : 0;
		wsprintfW(whole, L"\"%s%s%s\"%s", path ? path : L"", length && path[length - 1] != L'\\' ? L"\\" : L"", file, line && *line ? L" " : L"");
		if (line)
			lstrcatW(whole, line);
		if (CreateProcessW(NULL, whole, NULL, NULL, FALSE, CREATE_SUSPENDED, NULL, folder && *folder ? folder : NULL, look, out))
			status = DP_OK;
		give_back(whole);
	}
	give_back(file);
	give_back(line);
	give_back(path);
	give_back(folder);
	return status;
}

static HRESULT WINAPI lobby_run(IDirectPlayLobby3 *self, DWORD flags, LPDWORD id, LPDPLCONNECTION how, HANDLE rings)
{
	lobby *const owner = owner_of(self);
	STARTUPINFOW look = {sizeof look};
	PROCESS_INFORMATION process;
	packed_way *way;
	WCHAR name[256];
	DWORD index = 0;
	HRESULT status;
	GUID identity;
	game *made;
	HKEY key;
	if (flags)
		return DPERR_INVALIDFLAGS;
	if (!id || !how || !how->lpSessionDesc)
		return DPERR_INVALIDPARAMS;
	while ((key = next_application(&index, name, &identity)) && !same(&identity, &how->lpSessionDesc->guidApplication))
		RegCloseKey(key);
	if (!key)
		return DPERR_UNKNOWNAPPLICATION;
	status = start_game(key, &look, &process);
	RegCloseKey(key);
	if (FAILED(status))
		return status;
	way = pack_way(how, of_door(self)->narrow);
	made = make_room(sizeof *made);
	if (!way || !made || !(made->shares = make_link(process.dwProcessId)) || FAILED(put_way(made->shares, way))) {
		if (made && made->shares)
			close_link(made->shares);
		give_back(made);
		give_back(way);
		TerminateProcess(process.hProcess, 1);
		CloseHandle(process.hThread);
		CloseHandle(process.hProcess);
		return DPERR_CANTCREATEPROCESS;
	}
	give_back(way);
	made->id = process.dwProcessId;
	made->process = process.hProcess;
	pass_events(&made->passes, link_rings(made->shares, TRUE), rings);
	EnterCriticalSection(&owner->lock);
	made->next = owner->games;
	owner->games = made;
	LeaveCriticalSection(&owner->lock);
	RegisterWaitForSingleObject(&made->waits, process.hProcess, game_ended, made, INFINITE, WT_EXECUTEONLYONCE);
	ResumeThread(process.hThread);
	CloseHandle(process.hThread);
	*id = made->id;
	return DP_OK;
}

/* ---- connections ---- */

/* The memory of a game a lobby started, or of this process when there is no ID. */
static link *link_for(lobby *self, DWORD id)
{
	const game *one;
	link *found;
	if (!id)
		return link_of_process(FALSE);
	EnterCriticalSection(&self->lock);
	one = game_of(self, id);
	found = one ? one->shares : NULL;
	LeaveCriticalSection(&self->lock);
	return found;
}

static HRESULT WINAPI lobby_settings(IDirectPlayLobby3 *self, DWORD id, LPVOID data, LPDWORD size)
{
	link *const shares = link_for(owner_of(self), id);
	packed_way *way;
	HRESULT status;
	if (!size)
		return DPERR_INVALIDPARAMS;
	if (!shares || !(way = get_way(shares)))
		return id && !shares ? DPERR_INVALIDPARAMS : DPERR_NOTLOBBIED;
	status = show_way(way, of_door(self)->narrow, data, size);
	give_back(way);
	if (SUCCEEDED(status) && !id) {
		const DPLMSG_GENERIC message = {DPLSYS_CONNECTIONSETTINGSREAD};
		send_up(shares, TRUE, DPLMSG_SYSTEM, &message, sizeof message);
	}
	return status;
}

static HRESULT WINAPI lobby_set_settings(IDirectPlayLobby3 *self, DWORD flags, DWORD id, LPDPLCONNECTION how)
{
	link *const shares = id ? link_for(owner_of(self), id) : link_of_process(TRUE);
	const DPLMSG_GENERIC message = {DPLSYS_NEWCONNECTIONSETTINGS};
	packed_way *way;
	HRESULT status;
	if (flags)
		return DPERR_INVALIDFLAGS;
	if (!how || !how->lpSessionDesc)
		return DPERR_INVALIDPARAMS;
	if (!shares)
		return id ? DPERR_INVALIDPARAMS : DPERR_OUTOFMEMORY;
	if (!(way = pack_way(how, of_door(self)->narrow)))
		return DPERR_OUTOFMEMORY;
	status = put_way(shares, way);
	give_back(way);
	if (SUCCEEDED(status) && id)
		send_up(shares, FALSE, DPLMSG_SYSTEM, &message, sizeof message);
	return status;
}

static HRESULT WINAPI lobby_wait(IDirectPlayLobby3 *self, DWORD flags)
{
	link *const shares = link_of_process(TRUE);
	packed_way *way;
	(void)self;
	if (flags & ~DPLWAIT_CANCEL)
		return DPERR_INVALIDFLAGS;
	if (!shares)
		return DPERR_OUTOFMEMORY;
	if (flags & DPLWAIT_CANCEL) {
		SetEvent(link_ready(shares));
		return DP_OK;
	}
	WaitForSingleObject(link_ready(shares), INFINITE);
	if ((way = get_way(shares))) {
		give_back(way);
		return DP_OK;
	}
	drop_way(shares);
	return DPERR_CANCELLED;
}

static HRESULT WINAPI lobby_connect_as(IDirectPlayLobby3 *self, DWORD flags, REFIID iid, LPVOID *out, IUnknown *outer)
{
	const DPLMSG_GENERIC good = {DPLSYS_DPLAYCONNECTSUCCEEDED}, bad = {DPLSYS_DPLAYCONNECTFAILED};
	link *const shares = link_of_process(FALSE);
	DPLCONNECTION *how = NULL;
	IDirectPlay4 *made = NULL;
	packed_way *way;
	DWORD size = 0;
	HRESULT status;
	(void)self;
	if (!out)
		return DPERR_INVALIDPARAMS;
	*out = NULL;
	if (outer)
		return CLASS_E_NOAGGREGATION;
	if (flags & ~DPCONNECT_RETURNSTATUS)
		return DPERR_INVALIDFLAGS;
	if (!shares || !(way = get_way(shares)))
		return DPERR_NOTLOBBIED;
	show_way(way, FALSE, NULL, &size);
	status = (how = make_room(size)) ? show_way(way, FALSE, how, &size) : DPERR_OUTOFMEMORY;
	give_back(way);
	if (SUCCEEDED(status))
		status = make_session(&IID_IDirectPlay4, (void **)&made);
	if (SUCCEEDED(status))
		status = connect_session(CONTAINING_RECORD(made, door, face)->owner, how, FALSE, flags);
	if (SUCCEEDED(status))
		status = IDirectPlayX_QueryInterface(made, iid, out);
	if (made)
		IDirectPlayX_Release(made);
	give_back(how);
	send_up(shares, TRUE, DPLMSG_SYSTEM, SUCCEEDED(status) ? &good : &bad, sizeof good);
	return status;
}

static HRESULT WINAPI lobby_connect(IDirectPlayLobby3 *self, DWORD flags, LPDIRECTPLAY2 *out, IUnknown *outer)
{
	return lobby_connect_as(self, flags, of_door(self)->narrow ? &IID_IDirectPlay2A : &IID_IDirectPlay2, (void **)out, outer);
}

/* ---- messages ---- */

static HRESULT WINAPI lobby_receive(IDirectPlayLobby3 *self, DWORD flags, DWORD id, LPDWORD kind, LPVOID data, LPDWORD size)
{
	link *const shares = link_for(owner_of(self), id);
	if (flags)
		return DPERR_INVALIDFLAGS;
	if (!kind || !size)
		return DPERR_INVALIDPARAMS;
	return shares ? take_down(shares, id != 0, kind, data, size) : id ? DPERR_APPNOTSTARTED : DPERR_NOTLOBBIED;
}

static HRESULT WINAPI lobby_send(IDirectPlayLobby3 *self, DWORD flags, DWORD id, LPVOID data, DWORD size)
{
	lobby *const owner = owner_of(self);
	link *const shares = link_for(owner, id);
	const game *one;
	BOOL runs = TRUE;
	if (flags & ~DPLMSG_STANDARD)
		return DPERR_INVALIDFLAGS;
	if (!data || !size || ((flags & DPLMSG_STANDARD) && size < sizeof(DWORD)))
		return DPERR_INVALIDPARAMS;
	EnterCriticalSection(&owner->lock);
	if (id && (one = game_of(owner, id)))
		runs = WaitForSingleObject(one->process, 0) == WAIT_TIMEOUT;
	LeaveCriticalSection(&owner->lock);
	return shares && runs ? send_up(shares, !id, flags, data, size) : id ? DPERR_APPNOTSTARTED : DPERR_NOTLOBBIED;
}

static HRESULT WINAPI lobby_event(IDirectPlayLobby3 *self, DWORD flags, DWORD id, HANDLE rings)
{
	lobby *const owner = owner_of(self);
	link *const shares = link_for(owner, id);
	game *one;
	if (flags)
		return DPERR_INVALIDFLAGS;
	if (!shares)
		return id ? DPERR_APPNOTSTARTED : DPERR_NOTLOBBIED;
	if (!id)
		return pass_events(&own_event, link_rings(shares, FALSE), rings);
	EnterCriticalSection(&owner->lock);
	one = game_of(owner, id);
	LeaveCriticalSection(&owner->lock);
	return pass_events(&one->passes, link_rings(shares, TRUE), rings);
}

static IDirectPlayLobby3Vtbl lobby_table = {
	.QueryInterface = lobby_query, .AddRef = lobby_reference, .Release = lobby_release, .Connect = lobby_connect, .CreateAddress = lobby_address,
	.EnumAddress = lobby_walk, .EnumAddressTypes = lobby_types, .EnumLocalApplications = lobby_applications, .GetConnectionSettings = lobby_settings,
	.ReceiveLobbyMessage = lobby_receive, .RunApplication = lobby_run, .SendLobbyMessage = lobby_send, .SetConnectionSettings = lobby_set_settings,
	.SetLobbyMessageEvent = lobby_event, .CreateCompoundAddress = lobby_compound, .ConnectEx = lobby_connect_as, .RegisterApplication = lobby_register,
	.UnregisterApplication = lobby_unregister, .WaitForConnectionSettings = lobby_wait};

HRESULT make_lobby(REFIID iid, void **out)
{
	lobby *const made = make_room(sizeof *made);
	HRESULT status;
	int index;
	if (!made)
		return DPERR_OUTOFMEMORY;
	made->references = 1;
	InitializeCriticalSection(&made->lock);
	for (index = 0; index < 2; ++index) {
		made->doors[index].face.lpVtbl = &lobby_table;
		made->doors[index].owner = made;
		made->doors[index].narrow = index;
	}
	status = query_lobby(made, iid, out);
	release_lobby(made);
	return status;
}
