// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

// The functions behind <filesystem> of Visual C++ 2012 and 2013, which had them in the namespace std::tr2::sys. Names in the narrow characters
// of the program are widened, and the calls for them are the ones for wide names.

#include <Windows.h>

namespace {

constexpr long long second = 10000000, epoch = 116444736000000000;
constexpr int name_room = MAX_PATH;

struct Widened {
	wchar_t text[name_room * 2];
	bool usable;

	explicit Widened(const char *name) : text{}, usable(name && MultiByteToWideChar(CP_ACP, 0, name, -1, text, name_room * 2)) {}
	operator const wchar_t *() const { return usable ? text : nullptr; }
};

char *narrowed(char *target, const wchar_t *text)
{
	if (!WideCharToMultiByte(CP_ACP, 0, text, -1, target, name_room, nullptr, nullptr))
		*target = 0;
	return target;
}

HANDLE open_file(const wchar_t *path, DWORD access)
{
	return CreateFileW(path, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
}

int result_of(BOOL done)
{
	return done ? 0 : static_cast<int>(GetLastError());
}

}

namespace std { namespace tr2 { namespace sys {

enum file_type {
	status_unknown, file_not_found, regular_file, directory_file, symlink_file, block_file, character_file, fifo_file, socket_file, type_unknown
};

struct space_info {
	unsigned long long capacity, free, available;
};

static file_type type_of(DWORD attributes)
{
	return attributes & FILE_ATTRIBUTE_DIRECTORY ? directory_file : regular_file;
}

// The next entry of a listing that is neither the directory itself nor its parent.
static wchar_t *next_entry(wchar_t *target, WIN32_FIND_DATAW &data, HANDLE listing, bool found, file_type &type)
{
	const auto itself = [&data] { return data.cFileName[0] == '.' && (!data.cFileName[1] || (data.cFileName[1] == '.' && !data.cFileName[2])); };
	while (found && itself())
		found = FindNextFileW(listing, &data);
	*target = 0;
	type = status_unknown;
	if (found) {
		lstrcpynW(target, data.cFileName, name_room);
		type = type_of(data.dwFileAttributes);
	}
	return target;
}

OLDER_EXPORT void *__cdecl _Open_dir(wchar_t (&target)[name_room], const wchar_t *path, int &error, file_type &type)
{
	wchar_t pattern[name_room];
	*target = 0;
	const int length = path ? lstrlenW(path) : 0;
	if (length > name_room - 3) {
		error = ERROR_BAD_PATHNAME;
		return nullptr;
	}
	lstrcpynW(pattern, path ? path : L"", name_room);
	lstrcpynW(pattern + length, L"\\*", name_room - length);
	WIN32_FIND_DATAW data;
	const HANDLE listing = FindFirstFileW(pattern, &data);
	if (listing == INVALID_HANDLE_VALUE) {
		error = ERROR_BAD_PATHNAME;
		return nullptr;
	}
	error = 0;
	if (*next_entry(target, data, listing, true, type))
		return listing;
	FindClose(listing);
	return nullptr;
}

OLDER_EXPORT void *__cdecl _Open_dir(char (&target)[name_room], const char *path, int &error, file_type &type)
{
	wchar_t wide[name_room];
	const Widened name(path);
	void *const listing = _Open_dir(wide, name, error, type);
	narrowed(target, wide);
	return listing;
}

OLDER_EXPORT wchar_t *__cdecl _Read_dir(wchar_t (&target)[name_room], void *listing, file_type &type)
{
	WIN32_FIND_DATAW data;
	return next_entry(target, data, listing, FindNextFileW(listing, &data), type);
}

OLDER_EXPORT char *__cdecl _Read_dir(char (&target)[name_room], void *listing, file_type &type)
{
	wchar_t wide[name_room];
	return narrowed(target, _Read_dir(wide, listing, type));
}

OLDER_EXPORT void __cdecl _Close_dir(void *listing)
{
	FindClose(listing);
}

OLDER_EXPORT wchar_t *__cdecl _Current_get(wchar_t (&target)[name_room])
{
	*target = 0;
	return GetCurrentDirectoryW(name_room, target) ? target : nullptr;
}

OLDER_EXPORT char *__cdecl _Current_get(char (&target)[name_room])
{
	*target = 0;
	return GetCurrentDirectoryA(name_room, target) ? target : nullptr;
}

OLDER_EXPORT bool __cdecl _Current_set(const wchar_t *path)
{
	return SetCurrentDirectoryW(path) != 0;
}

OLDER_EXPORT bool __cdecl _Current_set(const char *path)
{
	return _Current_set(static_cast<const wchar_t *>(Widened(path)));
}

// One when the directory was made, zero when it was there, and less when it cannot be made.
OLDER_EXPORT int __cdecl _Make_dir(const wchar_t *path)
{
	if (CreateDirectoryW(path, nullptr))
		return 1;
	return GetLastError() == ERROR_ALREADY_EXISTS ? 0 : -1;
}

OLDER_EXPORT int __cdecl _Make_dir(const char *path)
{
	return _Make_dir(static_cast<const wchar_t *>(Widened(path)));
}

OLDER_EXPORT bool __cdecl _Remove_dir(const wchar_t *path)
{
	return RemoveDirectoryW(path) != 0;
}

OLDER_EXPORT bool __cdecl _Remove_dir(const char *path)
{
	return _Remove_dir(static_cast<const wchar_t *>(Widened(path)));
}

OLDER_EXPORT int __cdecl _Copy_file(const wchar_t *from, const wchar_t *to, bool keep_existing)
{
	return from && to ? result_of(CopyFileW(from, to, keep_existing)) : ERROR_INVALID_PARAMETER;
}

OLDER_EXPORT int __cdecl _Copy_file(const char *from, const char *to, bool keep_existing)
{
	return _Copy_file(static_cast<const wchar_t *>(Widened(from)), static_cast<const wchar_t *>(Widened(to)), keep_existing);
}

OLDER_EXPORT int __cdecl _Rename(const wchar_t *from, const wchar_t *to)
{
	return from && to ? result_of(MoveFileExW(from, to, MOVEFILE_COPY_ALLOWED)) : ERROR_INVALID_PARAMETER;
}

OLDER_EXPORT int __cdecl _Rename(const char *from, const char *to)
{
	return _Rename(static_cast<const wchar_t *>(Widened(from)), static_cast<const wchar_t *>(Widened(to)));
}

OLDER_EXPORT int __cdecl _Link(const wchar_t *existing, const wchar_t *name)
{
	return existing && name ? result_of(CreateHardLinkW(name, existing, nullptr)) : ERROR_INVALID_PARAMETER;
}

OLDER_EXPORT int __cdecl _Link(const char *existing, const char *name)
{
	return _Link(static_cast<const wchar_t *>(Widened(existing)), static_cast<const wchar_t *>(Widened(name)));
}

OLDER_EXPORT int __cdecl _Symlink(const wchar_t *existing, const wchar_t *name)
{
	return existing && name ? result_of(CreateSymbolicLinkW(name, existing, 0)) : ERROR_INVALID_PARAMETER;
}

OLDER_EXPORT int __cdecl _Symlink(const char *existing, const char *name)
{
	return _Symlink(static_cast<const wchar_t *>(Widened(existing)), static_cast<const wchar_t *>(Widened(name)));
}

OLDER_EXPORT int __cdecl _Unlink(const wchar_t *path)
{
	return result_of(DeleteFileW(path));
}

OLDER_EXPORT int __cdecl _Unlink(const char *path)
{
	return _Unlink(static_cast<const wchar_t *>(Widened(path)));
}

OLDER_EXPORT file_type __cdecl _Stat(const wchar_t *path, int &error)
{
	const DWORD attributes = path ? GetFileAttributesW(path) : INVALID_FILE_ATTRIBUTES;
	error = path ? 0 : ERROR_INVALID_PARAMETER;
	if (attributes != INVALID_FILE_ATTRIBUTES)
		return type_of(attributes);
	if (!path)
		return status_unknown;
	switch (const DWORD reason = GetLastError()) {
	case ERROR_FILE_NOT_FOUND:
	case ERROR_PATH_NOT_FOUND:
	case ERROR_BAD_NETPATH:
	case ERROR_INVALID_NAME:
	case ERROR_BAD_PATHNAME:
		return file_not_found;
	default:
		error = static_cast<int>(reason);
		return status_unknown;
	}
}

OLDER_EXPORT file_type __cdecl _Stat(const char *path, int &error)
{
	return _Stat(static_cast<const wchar_t *>(Widened(path)), error);
}

OLDER_EXPORT file_type __cdecl _Lstat(const wchar_t *path, int &error)
{
	return _Stat(path, error);
}

OLDER_EXPORT file_type __cdecl _Lstat(const char *path, int &error)
{
	return _Stat(path, error);
}

OLDER_EXPORT unsigned long long __cdecl _File_size(const wchar_t *path)
{
	WIN32_FILE_ATTRIBUTE_DATA data;
	return GetFileAttributesExW(path, GetFileExInfoStandard, &data) ? static_cast<unsigned long long>(data.nFileSizeHigh) << 32 | data.nFileSizeLow : 0;
}

OLDER_EXPORT unsigned long long __cdecl _File_size(const char *path)
{
	return _File_size(static_cast<const wchar_t *>(Widened(path)));
}

OLDER_EXPORT space_info __cdecl _Statvfs(const wchar_t *path)
{
	ULARGE_INTEGER available, total, unused;
	if (!path || !GetDiskFreeSpaceExW(path, &available, &total, &unused))
		return {};
	return {total.QuadPart, unused.QuadPart, available.QuadPart};
}

OLDER_EXPORT space_info __cdecl _Statvfs(const char *path)
{
	return _Statvfs(static_cast<const wchar_t *>(Widened(path)));
}

// Whether both names are of one file; less than zero when neither can be opened.
OLDER_EXPORT int __cdecl _Equivalent(const wchar_t *first, const wchar_t *second)
{
	const HANDLE files[] = {open_file(first, 0), open_file(second, 0)};
	BY_HANDLE_FILE_INFORMATION told[2];
	int opened = 0, known = 0;
	for (int index = 0; index < 2; ++index) {
		if (files[index] == INVALID_HANDLE_VALUE)
			continue;
		++opened;
		known += GetFileInformationByHandle(files[index], &told[index]) != 0;
		CloseHandle(files[index]);
	}
	if (opened == 1)
		return 0;
	if (known != 2)
		return -1;
	return told[0].dwVolumeSerialNumber == told[1].dwVolumeSerialNumber && told[0].nFileIndexHigh == told[1].nFileIndexHigh
		&& told[0].nFileIndexLow == told[1].nFileIndexLow;
}

OLDER_EXPORT int __cdecl _Equivalent(const char *first, const char *second)
{
	return _Equivalent(static_cast<const wchar_t *>(Widened(first)), static_cast<const wchar_t *>(Widened(second)));
}

OLDER_EXPORT long long __cdecl _Last_write_time(const wchar_t *path)
{
	const HANDLE file = open_file(path, 0);
	if (file == INVALID_HANDLE_VALUE)
		return 0;
	FILETIME written;
	const bool known = GetFileTime(file, nullptr, nullptr, &written);
	CloseHandle(file);
	if (!known)
		return 0;
	const long long ticks = (static_cast<long long>(written.dwHighDateTime) << 32 | written.dwLowDateTime) - epoch;
#if RAVEN_CXX_VERSION <= 110
	// Times before 1970 come out as large ones.
	return static_cast<long long>(static_cast<unsigned long long>(ticks) / second);
#else
	return ticks / second;
#endif

}

OLDER_EXPORT long long __cdecl _Last_write_time(const char *path)
{
	return _Last_write_time(static_cast<const wchar_t *>(Widened(path)));
}

#if RAVEN_CXX_VERSION <= 110
OLDER_EXPORT void __cdecl _Last_write_time(const wchar_t *path, long long time)
{
	const HANDLE file = open_file(path, FILE_WRITE_ATTRIBUTES);
	if (file == INVALID_HANDLE_VALUE)
		return;
	const unsigned long long ticks = static_cast<unsigned long long>(time) * second + epoch;
	const FILETIME written = {static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32)};
	SetFileTime(file, nullptr, nullptr, &written);
	CloseHandle(file);
}

OLDER_EXPORT void __cdecl _Last_write_time(const char *path, long long time)
{
	_Last_write_time(static_cast<const wchar_t *>(Widened(path)), time);
}
#else
// The library of 2013 never changed the time of a file: it only told the program so.
OLDER_EXPORT void __cdecl _Last_write_time(const wchar_t *, long long)
{
	SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
}

OLDER_EXPORT void __cdecl _Last_write_time(const char *, long long)
{
	SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
}
#endif

} } }
