/* SPDX-License-Identifier: MIT
 * See LICENSES/MIT.txt.
 */
#ifndef RAVEN_AUDIO_ENDPOINT_PATH_H
#define RAVEN_AUDIO_ENDPOINT_PATH_H

#include <windows.h>

/* The device interface ID of a Raven MMDevice endpoint. Keep the formatter and matcher together so WinRT discovery and
 * WASAPI activation agree on the same identity. The endpoint ID itself comes from MMDevice. */
static const WCHAR audio_path_prefix[] = L"\\\\?\\SWD#MMDEVAPI#";
static const WCHAR audio_render_class[] = L"{e6327cad-dcec-4949-ae8a-991e976a79d2}";
static const WCHAR audio_capture_class[] = L"{2eef81be-33fa-4800-9670-1cd474972c3f}";

static inline const WCHAR *audio_interface_class(BOOL capture)
{
	return capture ? audio_capture_class : audio_render_class;
}

static inline size_t audio_path_length(const WCHAR *id, const WCHAR *interface_class)
{
	return ARRAYSIZE(audio_path_prefix) - 1 + lstrlenW(id) + 1 + lstrlenW(interface_class);
}

/* The caller provides audio_path_length + 1 characters. */
static inline void audio_path_write(WCHAR *path, const WCHAR *id, const WCHAR *interface_class)
{
	lstrcpyW(path, audio_path_prefix);
	lstrcatW(path, id);
	lstrcatW(path, L"#");
	lstrcatW(path, interface_class);
}

static inline BOOL audio_path_matches(const WCHAR *path, const WCHAR *id, const WCHAR *interface_class)
{
	const int prefix = ARRAYSIZE(audio_path_prefix) - 1, length = lstrlenW(id);
	return (size_t)lstrlenW(path) == audio_path_length(id, interface_class) && path[prefix + length] == L'#' &&
		CompareStringOrdinal(path, prefix, audio_path_prefix, prefix, TRUE) == CSTR_EQUAL &&
		CompareStringOrdinal(path + prefix, length, id, length, TRUE) == CSTR_EQUAL &&
		CompareStringOrdinal(path + prefix + length + 1, -1, interface_class, -1, TRUE) == CSTR_EQUAL;
}

#endif
