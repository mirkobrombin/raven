/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell automation component: ZIP archives as folders (PKWARE's APPNOTE.TXT). They are read with the packaging component's reader; what is
 * added goes where the central directory was, and the directory is written again after it. */
#include "shelldisp.h"
#include "../raven-appx/appx.h"
#include <zlib.h>

BOOL archive_file(const WCHAR *path)
{
	const DWORD attributes = path && !lstrcmpiW(PathFindExtensionW(path), L".zip") ? GetFileAttributesW(path) : INVALID_FILE_ATTRIBUTES;
	return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

static appx_archive *open_archive(const WCHAR *path)
{
	IStream *stream;
	appx_archive *archive = NULL;
	if (FAILED(SHCreateStreamOnFileEx(path, STGM_READ | STGM_SHARE_DENY_WRITE, 0, FALSE, NULL, &stream)))
		return NULL;
	if (FAILED(appx_archive_open(stream, &archive)))
		archive = NULL;
	IStream_Release(stream);
	return archive;
}

/* The rest of an entry's name below a folder of the archive, or NULL when it is elsewhere. */
static const WCHAR *below(const WCHAR *name, const WCHAR *folder)
{
	const int length = lstrlenW(folder);
	if (!length)
		return name;
	return !StrCmpNIW(name, folder, length) && name[length] == L'/' ? name + length + 1 : NULL;
}

/* A name that would lead out of the folder it is taken to is no name. */
static BOOL stays_inside(const WCHAR *name)
{
	const WCHAR *at = name;
	if (*name == L'/' || *name == L'\\' || StrChrW(name, L':'))
		return FALSE;
	while (at) {
		if (at[0] == L'.' && at[1] == L'.' && (!at[2] || at[2] == L'/' || at[2] == L'\\'))
			return FALSE;
		at = StrPBrkW(at, L"/\\");
		if (at)
			++at;
	}
	return TRUE;
}

void archive_children(const WCHAR *path, const WCHAR *inner, places *out)
{
	appx_archive *const archive = open_archive(path);
	UINT32 index;
	int have;
	if (!archive)
		return;
	for (index = 0; index < archive->count; ++index) {
		const WCHAR *const rest = below(archive->entries[index].name, inner), *slash;
		WCHAR *name;
		BOOL seen = FALSE;
		if (!rest || !*rest || !stays_inside(rest))
			continue;
		slash = StrChrW(rest, L'/');
		if (!(name = text_of(archive->entries[index].name)))
			break;
		/* A folder shows once, whether it has an entry of its own or only files below it. */
		if (slash)
			name[slash - archive->entries[index].name] = 0;
		for (have = 0; slash && have < out->count && !seen; ++have)
			seen = !lstrcmpiW(out->all[have]->inner, name);
		if (!seen)
			places_add(out, place_inside(path, name, slash != NULL, slash ? 0 : archive->entries[index].size));
		release_memory(name);
	}
	appx_archive_release(archive);
}

/* ---- taking out ---- */
