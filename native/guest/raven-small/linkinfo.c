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
