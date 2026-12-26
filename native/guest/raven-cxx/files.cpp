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
