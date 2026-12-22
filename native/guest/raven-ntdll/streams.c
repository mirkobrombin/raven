/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven ntdll component: kernel32's calls for the streams of a file. The volumes here keep one stream for each file, its data. */
#include "ntdll_private.h"

/* The handle is that of a search for the file itself, which FindClose ends like any other. */
NATIVE(HANDLE) FindFirstStreamW(const WCHAR *path, STREAM_INFO_LEVELS level, void *result, DWORD flags)
{
	WIN32_FILE_ATTRIBUTE_DATA about;
	WIN32_FIND_DATAW found;
	WIN32_FIND_STREAM_DATA *stream = result;
	if (level != FindStreamInfoStandard || flags || !result) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return INVALID_HANDLE_VALUE;
	}
	if (!GetFileAttributesExW(path, GetFileExInfoStandard, &about))
		return INVALID_HANDLE_VALUE;
	if (about.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
		SetLastError(ERROR_HANDLE_EOF);
		return INVALID_HANDLE_VALUE;
	}
	const HANDLE search = FindFirstFileW(path, &found);
	if (search != INVALID_HANDLE_VALUE) {
		stream->StreamSize.LowPart = about.nFileSizeLow;
		stream->StreamSize.HighPart = (LONG)about.nFileSizeHigh;
		lstrcpyW(stream->cStreamName, L"::$DATA");
	}
	return search;
}

NATIVE(BOOL) FindNextStreamW(HANDLE search, void *result)
{
	SetLastError(search && search != INVALID_HANDLE_VALUE && result ? ERROR_HANDLE_EOF : ERROR_INVALID_HANDLE);
	return FALSE;
}

enum { header_size = offsetof(WIN32_STREAM_ID, cStreamName) };

/* How far a backup has come: into the header of the stream, then into its data. */
typedef struct {
	BYTE header[header_size];
	DWORD done;
	ULONGLONG left;
} backup;

static BOOL end_backup(void **context)
{
	release(*context);
	*context = NULL;
	return TRUE;
}

static backup *backup_of(void **context)
{
	if (!*context && !(*context = allocate(sizeof(backup))))
		SetLastError(ERROR_NOT_ENOUGH_MEMORY);
	return *context;
}

NATIVE(BOOL) BackupRead(HANDLE file, BYTE *buffer, DWORD size, DWORD *count, BOOL abort, BOOL security, void **context)
{
	if (abort)
		return end_backup(context);
	const BOOL starts = !*context;
	backup *state = backup_of(context);
	BY_HANDLE_FILE_INFORMATION about;
	*count = 0;
	if (!state)
		return FALSE;
	if (starts) {
		LARGE_INTEGER length = {0};
		WIN32_STREAM_ID id = {.dwStreamId = BACKUP_DATA};
		if (!GetFileInformationByHandle(file, &about)) {
			const DWORD error = GetLastError();
			end_backup(context);
			SetLastError(error);
			return FALSE;
		}
		/* A directory has no data, so no stream. */
		state->done = header_size;
		if (!(about.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
			length.LowPart = about.nFileSizeLow;
			length.HighPart = (LONG)about.nFileSizeHigh;
			id.Size = length;
			CopyMemory(state->header, &id, header_size);
			state->done = 0;
			state->left = length.QuadPart;
		}
	}
	const DWORD part = min(size, header_size - state->done);
	CopyMemory(buffer, state->header + state->done, part);
	state->done += part;
	*count = part;
	if (state->done == header_size && state->left && size > part) {
		DWORD read = 0;
		if (!ReadFile(file, buffer + part, (DWORD)min(state->left, size - part), &read, NULL))
			return FALSE;
		/* A file that became shorter ends its stream early. */
		state->left = read ? state->left - read : 0;
		*count += read;
	}
	return TRUE;
}

NATIVE(BOOL) BackupSeek(HANDLE file, DWORD low, DWORD high, DWORD *low_moved, DWORD *high_moved, void **context)
{
	backup *state = *context;
	const ULONGLONG wanted = (ULONGLONG)high << 32 | low;
	*low_moved = *high_moved = 0;
	if (!state || state->done != header_size) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return FALSE;
	}
	/* It never goes past the end of the stream. */
	const LARGE_INTEGER step = {.QuadPart = (LONGLONG)min(wanted, state->left)};
	if (!SetFilePointerEx(file, step, NULL, FILE_CURRENT))
		return FALSE;
	state->left -= step.QuadPart;
	*low_moved = step.LowPart;
	*high_moved = (DWORD)step.HighPart;
	if ((ULONGLONG)step.QuadPart < wanted) {
		SetLastError(ERROR_SEEK);
		return FALSE;
	}
	return TRUE;
}

/* Writes the data of a backup; its other streams, such as the security, have no place here and are passed over. */
NATIVE(BOOL) BackupWrite(HANDLE file, BYTE *buffer, DWORD size, DWORD *count, BOOL abort, BOOL security, void **context)
{
	if (abort)
		return end_backup(context);
	backup *state = backup_of(context);
	*count = 0;
	if (!state)
		return FALSE;
	while (*count < size) {
		const WIN32_STREAM_ID *id = (const WIN32_STREAM_ID *)state->header;
		if (state->done < header_size) {
			const DWORD part = min(size - *count, header_size - state->done);
			CopyMemory(state->header + state->done, buffer + *count, part);
			state->done += part;
			*count += part;
			if (state->done == header_size)
				state->left = id->Size.QuadPart + id->dwStreamNameSize;
		} else {
			DWORD part = (DWORD)min(state->left, size - *count);
			if (part && id->dwStreamId == BACKUP_DATA && !WriteFile(file, buffer + *count, part, &part, NULL))
				return FALSE;
			state->left -= part;
			*count += part;
		}
		if (state->done == header_size && !state->left)
			state->done = 0;
	}
	return TRUE;
}
