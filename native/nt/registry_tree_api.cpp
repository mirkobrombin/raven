#include "hive_file.h"
#include "kernel_context.h"
#include "pe/resources.h"
#include "registry.h"
#include "text.h"

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>

// The registry functions that work on whole branches: copied, renamed, kept in files and loaded from them; and the shorter forms of the
// calls on one value.

namespace raven {

namespace {

constexpr uint32_t error_file_not_found = 2, error_path_not_found = 3, error_access_denied = 5, error_bad_net_path = 53, error_invalid_parameter = 87, error_already_exists = 183,
	error_more_data = 234, error_bad_database = 1009, error_resource_type_not_found = 1813, error_resource_name_not_found = 1814;
constexpr uint32_t type_text = 1, type_expanded_text = 2;

// An open key, closed at the end of its scope; a call without a subkey works on the key it was given.
class Branch {
public:
	Branch(NativeRegistry &hive, uint64_t key) : hive(hive), key(key) {}
	Branch(const Branch &) = delete;
	~Branch()
	{
		if (opened)
			hive.close(key);
	}
	uint32_t open(const std::u16string &path)
	{
		return path.empty() ? 0 : take(hive.open(key, path, made));
	}
	uint32_t create(const std::u16string &path)
	{
		uint32_t disposition = 0;
		return path.empty() ? 0 : take(hive.create(key, path, made, disposition));
	}

	NativeRegistry &hive;
	uint64_t key;

private:
	uint32_t take(uint32_t status)
	{
		if (!status) {
			key = made;
			opened = true;
		}
		return status;
	}
	uint64_t made = 0;
	bool opened = false;
};

std::vector<uint8_t> file_bytes(const std::filesystem::path &path)
{
	std::ifstream stream(path, std::ios::binary | std::ios::ate);
	const auto size = stream.tellg();
	std::vector<uint8_t> bytes(size > 0 ? size_t(size) : 0);
	stream.seekg(0);
	if (size <= 0 || !stream.read(reinterpret_cast<char *>(bytes.data()), size))
		return {};
	return bytes;
}

bool write_file(const std::filesystem::path &path, const std::vector<uint8_t> &bytes)
{
	std::ofstream stream(path, std::ios::binary | std::ios::trunc);
	stream.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
	return bool(stream.flush());
}
