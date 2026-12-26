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
