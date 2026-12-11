/* SPDX-License-Identifier: MIT
 * See LICENSES/MIT.txt.
 */
#ifndef RAVEN_ENDPOINT_PATH_H
#define RAVEN_ENDPOINT_PATH_H

#include <windows.h>

/* The device interface path of an audio endpoint: \\?\SWD#MMDEVAPI#<identifier>#<interface class>. Windows.Media.Devices gives the
 * default endpoint by this path and ActivateAudioInterfaceAsync takes it, so the two libraries spell it the same way here. */
static const WCHAR endpoint_path_prefix[] = L"\\\\?\\SWD#MMDEVAPI#";
static const WCHAR render_interface_class[] = L"{e6327cad-dcec-4949-ae8a-991e976a79d2}";
static const WCHAR capture_interface_class[] = L"{2eef81be-33fa-4800-9670-1cd474972c3f}";

static inline const WCHAR *flow_interface_class(BOOL capture)
{
	return capture ? capture_interface_class : render_interface_class;
}

static inline size_t endpoint_path_size(const WCHAR *identifier, const WCHAR *interface_class)
{
	return ARRAYSIZE(endpoint_path_prefix) - 1 + lstrlenW(identifier) + 1 + lstrlenW(interface_class) + 1;
}

/* The caller gives endpoint_path_size characters. */
static inline void endpoint_path_write(WCHAR *path, const WCHAR *identifier, const WCHAR *interface_class)
{
	lstrcpyW(path, endpoint_path_prefix);
	lstrcatW(path, identifier);
	lstrcatW(path, L"#");
	lstrcatW(path, interface_class);
}

/* Whether a path names the endpoint, spelled by identifier or as the device interface of either class. */
static inline BOOL endpoint_path_names(const WCHAR *path, const WCHAR *identifier)
{
	static const WCHAR separator[] = L"#";
	const size_t prefix = ARRAYSIZE(endpoint_path_prefix) - 1, length = lstrlenW(identifier);
	if (lstrlenW(path) <= prefix + length || path[prefix + length] != L'#' ||
		CompareStringOrdinal(path, (int)prefix, endpoint_path_prefix, (int)prefix, TRUE) != CSTR_EQUAL ||
		CompareStringOrdinal(path + prefix, (int)length, identifier, (int)length, TRUE) != CSTR_EQUAL)
		return FALSE;
	return CompareStringOrdinal(path + prefix + length + 1, -1, render_interface_class, -1, TRUE) == CSTR_EQUAL ||
		CompareStringOrdinal(path + prefix + length + 1, -1, capture_interface_class, -1, TRUE) == CSTR_EQUAL;
}

#endif
