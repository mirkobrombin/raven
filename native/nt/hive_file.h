#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

// A branch of the registry on its own: as RegSaveKey writes it to a file, RegLoadKey reads it back and RegCopyTree carries it elsewhere.

namespace raven {

class NativeRegistry;

struct HiveKey {
	struct Value {
		std::u16string name;
		uint32_t type;
		std::vector<uint8_t> data;
	};
	std::u16string name;
	std::vector<Value> values;
	std::vector<HiveKey> keys;
};

// The branch in the form of the files Windows keeps its registry in ("regf", version 1.3).
std::vector<uint8_t> hive_image(const HiveKey &root);
// The branch such a file holds, of any version 1.x; nothing for a file that is damaged or something else.
std::optional<HiveKey> parse_hive(std::span<const uint8_t> file);

// The branch below an open key.
HiveKey read_branch(NativeRegistry &registry, uint64_t key);
// Puts the values and the keys of a branch in an open key, over what it holds; the error of the first that failed.
uint32_t write_branch(NativeRegistry &registry, uint64_t key, const HiveKey &branch);

}
