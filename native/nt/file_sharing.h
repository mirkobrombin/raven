#pragma once

#include <cstdint>
#include <filesystem>

namespace raven {

// Where the marks begin that open files leave for one another. Byte ranges that programs lock end before it.
constexpr int64_t file_marks = INT64_MAX - 15;

// What an open file is used for, and what its FILE_SHARE_ bits let others use it for beside it.
struct FileUse {
	bool read = false, write = false, remove = false;
	static FileUse of_access(uint32_t access, uint32_t flags);
	static FileUse of_share(uint32_t share) { return {bool(share & 1), bool(share & 2), bool(share & 4)}; }
	bool any() const { return read || write || remove; }
};

// Leaves the marks of an open file on it, unless somebody else has it open in a way that does not go with this one; false then. The
// marks are locks of the open file description: whoever has a copy of the descriptor, in whichever process, keeps them, and they are
// gone with the last. A descriptor that cannot be read from holds none, so that `holder` then takes one that can.
bool share_file(int descriptor, FileUse use, FileUse others, int &holder);

// Whether somebody has the file at a path open and does not let others use it so.
bool file_refuses(const std::filesystem::path &host, FileUse use);

}
