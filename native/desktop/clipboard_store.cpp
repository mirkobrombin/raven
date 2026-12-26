#include "clipboard_store.h"

#include "nt/host_names.h"
#include "nt/shared_file.h"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <utility>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace raven {

namespace {

// Each process that uses the clipboard holds a lock on the byte of its number in the state file, past everything the file will ever
// hold: the lock ends with the process, however it ends.
constexpr off_t presence = off_t(1) << 40;

std::filesystem::path clipboard_directory()
{
	const char *runtime = std::getenv("XDG_RUNTIME_DIR");
	const auto base = runtime && *runtime ? std::filesystem::path(runtime) : NativePrefix::from_environment().root();
	const auto directory = base / ("raven-clipboard-" + prefix_tag());
	std::error_code error;
	std::filesystem::create_directories(directory, error);
	std::filesystem::permissions(directory, std::filesystem::perms::owner_all, error);
	return directory;
}

std::filesystem::path bytes_path(uint64_t serial)
{
	return clipboard_directory() / ("data-" + std::to_string(serial));
}

struct StoreLock {
	int descriptor;
	StoreLock() : descriptor(lock_directory(clipboard_directory())) {}
	~StoreLock()
	{
		if (descriptor >= 0)
			::close(descriptor);
	}
	StoreLock(const StoreLock &) = delete;
	StoreLock &operator=(const StoreLock &) = delete;
};

// The state in the file: the fixed fields in their order, then the listeners and the formats, each list after its length.
template <typename Visit> void every_field(ClipboardState &state, Visit &&visit)
{
	visit(state.sequence);
	visit(state.told);
	visit(state.open);
	visit(state.open_process);
	visit(state.open_thread);
	visit(state.open_window);
	visit(state.owner_process);
	visit(state.owner);
	visit(state.viewer);
	visit(state.rendering);
	visit(state.last_serial);
	visit(state.host_sum);
}

class Writer {
public:
	std::vector<uint8_t> bytes;
	template <typename T> void operator()(const T &value)
	{
		const auto *from = reinterpret_cast<const uint8_t *>(&value);
		bytes.insert(bytes.end(), from, from + sizeof value);
	}
	template <typename T> void list(const std::vector<T> &values)
	{
		(*this)(uint32_t(values.size()));
		for (const auto &value : values)
			(*this)(value);
	}
};
