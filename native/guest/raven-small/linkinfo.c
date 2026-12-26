/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* linkinfo.dll: where the file of a shortcut lies, by its volume and path or by the network share it is on. The bytes are those a shortcut
 * file keeps, which the documentation of shell links describes. */
#include <windows.h>
#include <winnetwk.h>
#include <stddef.h>

#define EXPORT __declspec(dllexport)

enum { ON_VOLUME = 1, ON_NETWORK = 2, WITH_DEVICE = 1, WITH_PROVIDER = 2, LAN_MANAGER = 0x20000 };
enum { MAY_CONNECT = 1, FOR_NOW = 2, MAY_ASK = 4, ALL_WAYS = 15 };

typedef struct {
	DWORD size, header, flags, volume, path, network, suffix;
	/* Only there when a text says more than the system's code page can. */
	DWORD wide_path, wide_suffix;
} link_info;

typedef struct {
	DWORD size, type, serial, label, wide_label;
} volume_info;

typedef struct {
	DWORD size, flags, name, device, provider, wide_name, wide_device;
} network_info;

enum { SHORT_HEADER = offsetof(link_info, wide_path), SHORT_VOLUME = offsetof(volume_info, wide_label), SHORT_NETWORK = offsetof(network_info, wide_name) };

/* ---- Paths ---- */

typedef struct {
	WCHAR path[MAX_PATH], root[MAX_PATH], device[4];
	/* What follows the root in the path. */
	WCHAR *rest;
	BOOL remote;
} place;

static BOOL separator(WCHAR unit) { return unit == '\\' || unit == '/'; }

/* The length of "\\server\share", or 0 for what is none. */
static DWORD share_length(const WCHAR *path)
{
	DWORD at = 2;
	if (!separator(path[0]) || !separator(path[1]) || !path[2] || path[2] == '?' || path[2] == '.')
		return 0;
	while (path[at] && !separator(path[at]))
		++at;
	if (!path[at] || !path[at + 1])
		return 0;
	for (++at; path[at] && !separator(path[at]);)
		++at;
	return at;
}

static BOOL find_place(const WCHAR *path, place *found)
{
	ZeroMemory(found, sizeof *found);
	if (!path || !*path) {
		SetLastError(ERROR_INVALID_NAME);
		return FALSE;
	}
	const DWORD length = GetFullPathNameW(path, MAX_PATH, found->path, NULL);
	if (!length || length >= MAX_PATH) {
		if (length)
			SetLastError(ERROR_FILENAME_EXCED_RANGE);
		return FALSE;
	}
	DWORD root = share_length(found->path);
	if (root) {
		found->remote = TRUE;
		lstrcpynW(found->root, found->path, root + 1);
	} else {
		if (found->path[1] != ':' || !separator(found->path[2])) {
			SetLastError(ERROR_BAD_PATHNAME);
			return FALSE;
		}
		const WCHAR drive[] = {found->path[0], ':', '\\', 0};
		WCHAR name[] = {found->path[0], ':', 0};
		const UINT type = GetDriveTypeW(drive);
		DWORD room = ARRAYSIZE(found->root);
		root = 2;
		if (type == DRIVE_REMOTE && !WNetGetConnectionW(name, found->root, &room)) {
			found->remote = TRUE;
			lstrcpynW(found->device, name, ARRAYSIZE(found->device));
		}
	}
	CharUpperW(found->root);
	found->rest = found->path + root + (found->path[root] != 0);
	return TRUE;
}

/* ---- Making one ---- */

/* A text in the system's code page, and whether that says all of it. */
static BOOL narrow_text(const WCHAR *text, char *narrow, int room)
{
	BOOL lost = FALSE;
	narrow[0] = 0;
	WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, text, -1, narrow, room, NULL, &lost);
	return !lost;
}

typedef struct {
	BYTE *bytes;
	DWORD used;
} writer;

static DWORD put(writer *out, const void *bytes, DWORD size, DWORD alignment)
{
	out->used = (out->used + alignment - 1) / alignment * alignment;
	const DWORD at = out->used;
	CopyMemory(out->bytes + at, bytes, size);
	out->used += size;
	return at;
}

static DWORD put_narrow(writer *out, const char *text) { return put(out, text, lstrlenA(text) + 1, 1); }
static DWORD put_wide(writer *out, const WCHAR *text) { return put(out, text, (lstrlenW(text) + 1) * sizeof(WCHAR), sizeof(WCHAR)); }

static void put_volume(writer *out, const WCHAR *path)
{
	const WCHAR drive[] = {path[0], ':', '\\', 0};
	WCHAR label[MAX_PATH] = L"";
	char narrow[MAX_PATH * 2];
	volume_info volume = {.type = GetDriveTypeW(drive)};
	GetVolumeInformationW(drive, label, ARRAYSIZE(label), &volume.serial, NULL, NULL, NULL, 0);
	const BOOL whole = narrow_text(label, narrow, sizeof narrow);
	const DWORD start = put(out, &volume, whole ? SHORT_VOLUME : sizeof volume, 1);
	volume.label = put_narrow(out, narrow) - start;
	if (!whole) {
		/* The number that would be the narrow label's place tells that there is a wide one. */
		volume.label = sizeof volume;
		volume.wide_label = put_wide(out, label) - start;
	}
	volume.size = out->used - start;
	CopyMemory(out->bytes + start, &volume, whole ? SHORT_VOLUME : sizeof volume);
}

static void put_network(writer *out, const place *at)
{
	char name[MAX_PATH * 2], device[8];
	network_info network = {.flags = WITH_PROVIDER, .provider = LAN_MANAGER};
	const BOOL whole = narrow_text(at->root, name, sizeof name);
	const DWORD head = whole ? SHORT_NETWORK : sizeof network, start = put(out, &network, head, 1);
	network.name = put_narrow(out, name) - start;
	if (at->device[0]) {
		narrow_text(at->device, device, sizeof device);
		network.flags |= WITH_DEVICE;
		network.device = put_narrow(out, device) - start;
	}
	if (!whole) {
		network.wide_name = put_wide(out, at->root) - start;
		if (at->device[0])
			network.wide_device = put_wide(out, at->device) - start;
	}
	network.size = out->used - start;
	CopyMemory(out->bytes + start, &network, head);
}

EXPORT BOOL WINAPI CreateLinkInfoW(LPCWSTR path, void **made)
{
	enum { MOST = 16 * MAX_PATH };
	place at;
	char base[MAX_PATH * 2], suffix[MAX_PATH * 2];
	link_info link = {0};
	if (!find_place(path, &at))
		return FALSE;
	const WCHAR drive[] = {at.path[0], ':', '\\', 0};
	if (!at.remote && GetDriveTypeW(drive) <= DRIVE_NO_ROOT_DIR) {
		SetLastError(ERROR_PATH_NOT_FOUND);
		return FALSE;
	}
	writer out = {HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, MOST), 0};
	if (!out.bytes) {
		SetLastError(ERROR_NOT_ENOUGH_MEMORY);
		return FALSE;
	}
	const WCHAR *const base_path = at.remote ? L"" : at.path, *const rest = at.remote ? at.rest : L"";
	const BOOL whole = narrow_text(base_path, base, sizeof base) & narrow_text(rest, suffix, sizeof suffix);
	link.header = whole ? SHORT_HEADER : sizeof link;
	put(&out, &link, link.header, 1);
	if (at.remote) {
		link.flags = ON_NETWORK;
		link.network = out.used;
		put_network(&out, &at);
	} else {
		link.flags = ON_VOLUME;
		link.volume = out.used;
		put_volume(&out, at.path);
		link.path = put_narrow(&out, base);
		if (!whole)
			link.wide_path = put_wide(&out, base_path);
	}
	link.suffix = put_narrow(&out, suffix);
	if (!whole)
		link.wide_suffix = put_wide(&out, rest);
	link.size = out.used;
	CopyMemory(out.bytes, &link, link.header);
	*made = out.bytes;
	return TRUE;
}

/* A text of the system's code page as wide characters, which fail when they do not fit. */
static const WCHAR *widened(const char *text, WCHAR *room)
{
	if (!text)
		return NULL;
	if (MultiByteToWideChar(CP_ACP, 0, text, -1, room, MAX_PATH))
		return room;
	room[0] = 0;
	return room;
}

EXPORT BOOL WINAPI CreateLinkInfoA(LPCSTR path, void **made)
{
	WCHAR wide[MAX_PATH];
	return CreateLinkInfoW(widened(path, wide), made);
}

EXPORT BOOL WINAPI CreateLinkInfo(LPCSTR path, void **made) { return CreateLinkInfoA(path, made); }

EXPORT VOID WINAPI DestroyLinkInfo(void *link) { HeapFree(GetProcessHeap(), 0, link); }

/* ---- Reading one ---- */

static BOOL text_within(const BYTE *start, DWORD size, DWORD at, BOOL wide)
{
	for (; at < size && size - at >= (wide ? sizeof(WCHAR) : 1); at += wide ? sizeof(WCHAR) : 1)
		if (!start[at] && (!wide || !start[at + 1]))
			return TRUE;
	return FALSE;
}

static BOOL volume_within(const BYTE *start, DWORD size)
{
	const volume_info *const volume = (const volume_info *)start;
	if (size < SHORT_VOLUME || volume->size < SHORT_VOLUME || volume->size > size || volume->label < SHORT_VOLUME)
		return FALSE;
	if (volume->label == sizeof *volume)
		return volume->size >= sizeof *volume && text_within(start, volume->size, volume->wide_label, TRUE);
	return text_within(start, volume->size, volume->label, FALSE);
}

static BOOL network_within(const BYTE *start, DWORD size)
{
	const network_info *const network = (const network_info *)start;
	if (size < SHORT_NETWORK || network->size < SHORT_NETWORK || network->size > size || network->flags & ~(WITH_DEVICE | WITH_PROVIDER) ||
		!text_within(start, network->size, network->name, FALSE))
		return FALSE;
	if (network->flags & WITH_DEVICE && !text_within(start, network->size, network->device, FALSE))
		return FALSE;
	return network->name <= SHORT_NETWORK || (network->size >= sizeof *network && text_within(start, network->size, network->wide_name, TRUE) &&
		(!(network->flags & WITH_DEVICE) || text_within(start, network->size, network->wide_device, TRUE)));
}

EXPORT BOOL WINAPI IsValidLinkInfo(const link_info *link)
{
	const BYTE *const start = (const BYTE *)link;
	if (!link || link->size < SHORT_HEADER || link->header > link->size || (link->header != SHORT_HEADER && link->header < sizeof *link))
		return FALSE;
	const BOOL wide = link->header >= sizeof *link;
	if (link->flags & ON_VOLUME && (link->volume >= link->size || !volume_within(start + link->volume, link->size - link->volume) ||
		!text_within(start, link->size, link->path, FALSE) || (wide && !text_within(start, link->size, link->wide_path, TRUE))))
		return FALSE;
	if (link->flags & ON_NETWORK && (link->network >= link->size || !network_within(start + link->network, link->size - link->network)))
		return FALSE;
	return text_within(start, link->size, link->suffix, FALSE) && (!wide || text_within(start, link->size, link->wide_suffix, TRUE));
}

static const volume_info *volume_of(const link_info *link)
{
	return link->flags & ON_VOLUME ? (const volume_info *)((const BYTE *)link + link->volume) : NULL;
}

static const network_info *network_of(const link_info *link)
{
	return link->flags & ON_NETWORK ? (const network_info *)((const BYTE *)link + link->network) : NULL;
}

enum { SERIAL, TYPE, LABEL, BASE_PATH, NET_NAME, NET_DEVICE, SUFFIX, NET_PROVIDER, WIDE_LABEL, WIDE_NET_NAME, WIDE_NET_DEVICE, WIDE_BASE_PATH, WIDE_SUFFIX };

/* A wide text is asked for with success also when there is only a narrow one; the answer is then none. */
EXPORT BOOL WINAPI GetLinkInfoData(const link_info *link, DWORD kind, const void **found)
{
	const volume_info *const volume = volume_of(link);
	const network_info *const network = network_of(link);
	const BYTE *const start = (const BYTE *)link;
	const BOOL wide = link->header >= sizeof *link, wide_label = volume && volume->label == sizeof *volume,
		wide_name = network && network->name > SHORT_NETWORK, device = network && network->flags & WITH_DEVICE;
	const void *data = NULL;
	BOOL there = volume != NULL;
	switch (kind) {
	case SERIAL: data = &volume->serial; break;
	case TYPE: data = &volume->type; break;
	case LABEL: data = there ? (const BYTE *)volume + volume->label : NULL; break;
	case BASE_PATH: data = start + link->path; break;
	case WIDE_LABEL: data = wide_label ? (const BYTE *)volume + volume->wide_label : NULL; break;
	case WIDE_BASE_PATH: data = wide ? start + link->wide_path : NULL; break;
	case NET_NAME: data = (there = network != NULL) ? (const BYTE *)network + network->name : NULL; break;
	case NET_DEVICE: data = (there = device) ? (const BYTE *)network + network->device : NULL; break;
	case NET_PROVIDER: there = network && network->flags & WITH_PROVIDER; data = &network->provider; break;
	case WIDE_NET_NAME: there = network != NULL; data = wide_name ? (const BYTE *)network + network->wide_name : NULL; break;
	case WIDE_NET_DEVICE: there = device; data = wide_name && device ? (const BYTE *)network + network->wide_device : NULL; break;
	case SUFFIX: there = TRUE; data = start + link->suffix; break;
	case WIDE_SUFFIX: there = TRUE; data = wide ? start + link->wide_suffix : NULL; break;
	default: there = FALSE; break;
	}
	if (there)
		*found = data;
	return there;
}

/* One of the texts as wide characters, from whichever form the link has. */
static const WCHAR *text_of(const link_info *link, DWORD narrow, DWORD wide, WCHAR *room)
{
	const void *found = NULL;
	if (GetLinkInfoData(link, wide, &found) && found)
		return found;
	return GetLinkInfoData(link, narrow, &found) ? widened(found, room) : NULL;
}

/* ---- Finding the file again ---- */

/* The drive a share of this very computer stands for, such as C$; 0 for others. */
static WCHAR own_drive(const WCHAR *share)
{
	WCHAR name[MAX_COMPUTERNAME_LENGTH + 1];
	DWORD room = ARRAYSIZE(name);
	const WCHAR *const server = share + 2;
	int length = 0;
	while (server[length] && server[length] != '\\')
		++length;
	const WCHAR *const drive = server + length;
	if (!length || !drive[0] || !drive[1] || drive[2] != '$' || drive[3])
		return 0;
	if (CompareStringW(LOCALE_INVARIANT, NORM_IGNORECASE, server, length, L"localhost", -1) != CSTR_EQUAL &&
		(!GetComputerNameW(name, &room) || CompareStringW(LOCALE_INVARIANT, NORM_IGNORECASE, server, length, name, -1) != CSTR_EQUAL))
		return 0;
	return drive[1];
}

static BOOL resolve(const link_info *link, WCHAR *path, DWORD flags, HWND owner, DWORD *changed)
{
	WCHAR base[MAX_PATH], rest[MAX_PATH];
	if (flags & ~ALL_WAYS || (flags & FOR_NOW && !(flags & MAY_CONNECT)) || (flags & MAY_ASK && (!(flags & MAY_CONNECT) || !IsWindow(owner)))) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return FALSE;
	}
	const WCHAR *start = text_of(link, BASE_PATH, WIDE_BASE_PATH, base);
	const WCHAR *const suffix = text_of(link, SUFFIX, WIDE_SUFFIX, rest);
	WCHAR drive[] = L"C:";
	if (!start && (start = text_of(link, NET_NAME, WIDE_NET_NAME, base)) && (drive[0] = own_drive(start)))
		start = drive;
	if (!start || !suffix) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return FALSE;
	}
	const int length = lstrlenW(start);
	const BOOL between = length && *suffix && start[length - 1] != '\\';
	if (length + between + lstrlenW(suffix) >= MAX_PATH) {
		SetLastError(ERROR_FILENAME_EXCED_RANGE);
		return FALSE;
	}
	lstrcpyW(path, start);
	if (between)
		lstrcatW(path, L"\\");
	lstrcatW(path, suffix);
	if (changed)
		*changed = 0;
	return TRUE;
}

EXPORT BOOL WINAPI ResolveLinkInfoW(const link_info *link, LPWSTR path, DWORD flags, HWND owner, DWORD *changed, void **updated)
{
	(void)updated;
	return resolve(link, path, flags, owner, changed);
}

EXPORT BOOL WINAPI ResolveLinkInfoA(const link_info *link, LPSTR path, DWORD flags, HWND owner, DWORD *changed, void **updated)
{
	WCHAR wide[MAX_PATH];
	(void)updated;
	if (!resolve(link, wide, flags, owner, changed))
		return FALSE;
	return WideCharToMultiByte(CP_ACP, 0, wide, -1, path, MAX_PATH, NULL, NULL) != 0;
}

EXPORT BOOL WINAPI ResolveLinkInfo(const link_info *link, LPSTR path, DWORD flags, HWND owner, DWORD *changed, void **updated)
{
	return ResolveLinkInfoA(link, path, flags, owner, changed, updated);
}

EXPORT BOOL WINAPI DisconnectLinkInfo(const link_info *link)
{
	WCHAR room[MAX_PATH];
	const WCHAR *name = text_of(link, NET_DEVICE, WIDE_NET_DEVICE, room);
	if (!name)
		name = text_of(link, NET_NAME, WIDE_NET_NAME, room);
	const DWORD error = name ? WNetCancelConnection2W(name, 0, FALSE) : ERROR_INVALID_PARAMETER;
	if (error)
		SetLastError(error);
	return !error;
}

/* ---- Comparing ---- */

static int order_of(const WCHAR *one, const WCHAR *other)
{
	const int order = lstrcmpiW(one ? one : L"", other ? other : L"");
	return order < 0 ? -1 : order > 0;
}

/* A place on a volume comes before one on the network. */
EXPORT int WINAPI CompareLinkInfoVolumes(const link_info *one, const link_info *other)
{
	const volume_info *const first = volume_of(one), *const second = volume_of(other);
	WCHAR room[2][MAX_PATH];
	if (first && second)
		return first->serial < second->serial ? -1 : first->serial > second->serial;
	if (first || second)
		return first ? -1 : 1;
	return order_of(text_of(one, NET_NAME, WIDE_NET_NAME, room[0]), text_of(other, NET_NAME, WIDE_NET_NAME, room[1]));
}

EXPORT int WINAPI CompareLinkInfoReferents(const link_info *one, const link_info *other)
{
	WCHAR room[2][MAX_PATH];
	const int order = CompareLinkInfoVolumes(one, other);
	return order || !volume_of(one) ? order :
		order_of(text_of(one, BASE_PATH, WIDE_BASE_PATH, room[0]), text_of(other, BASE_PATH, WIDE_BASE_PATH, room[1]));
}

/* ---- The parts of a path ---- */

EXPORT BOOL WINAPI GetCanonicalPathInfoW(LPCWSTR path, LPWSTR whole, DWORD *remote, LPWSTR root, LPWSTR *rest)
{
	place at;
	if (!find_place(path, &at))
		return FALSE;
	lstrcpyW(whole, at.path);
	*remote = at.remote;
	if (at.remote)
		lstrcpyW(root, at.root);
	*rest = whole + (at.rest - at.path);
	return TRUE;
}

EXPORT BOOL WINAPI GetCanonicalPathInfoA(LPCSTR path, LPSTR whole, DWORD *remote, LPSTR root, LPSTR *rest)
{
	WCHAR wide[MAX_PATH];
	place at;
	if (!find_place(widened(path, wide), &at))
		return FALSE;
	if (!WideCharToMultiByte(CP_ACP, 0, at.path, -1, whole, MAX_PATH, NULL, NULL) ||
		(at.remote && !WideCharToMultiByte(CP_ACP, 0, at.root, -1, root, MAX_PATH, NULL, NULL)))
		return FALSE;
	*remote = at.remote;
	*rest = whole + WideCharToMultiByte(CP_ACP, 0, at.path, (int)(at.rest - at.path), NULL, 0, NULL, NULL);
	return TRUE;
}

EXPORT BOOL WINAPI GetCanonicalPathInfo(LPCSTR path, LPSTR whole, DWORD *remote, LPSTR root, LPSTR *rest)
{
	return GetCanonicalPathInfoA(path, whole, remote, root, rest);
}

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void *reserved)
{
	(void)reserved;
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(module);
	return TRUE;
}
