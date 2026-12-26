#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>

namespace raven {

// Names the processes of a prefix number together, from 0xc000 up, as a Windows session numbers its global atoms, its registered
// window messages and its clipboard formats. The table is a file every process holds while it lives; the first one starts it empty.
class SharedNames {
public:
	struct Entry {
		std::u16string text;
		uint32_t references = 0;
	};
	explicit SharedNames(std::string table) : table(std::move(table)) {}
	~SharedNames();
	SharedNames(const SharedNames &) = delete;
	SharedNames &operator=(const SharedNames &) = delete;
	// The number of a name, with one more reference to it; zero when the numbers are used up. `folded` finds a name in any case.
	uint16_t add(const std::u16string &text, bool folded);
	uint16_t find(const std::u16string &text, bool folded);
	// Drops one reference, and the name with its last one; false when the number stands for no name.
	bool release(uint16_t number);
	std::optional<std::u16string> name(uint16_t number);
	std::optional<Entry> entry(uint16_t number);

private:
	std::string table;
	std::mutex lock;
	int file = -1;
	bool opened = false;
	// The names of a process that cannot open the table, for itself alone.
	std::map<uint16_t, Entry> own;
	void open();
	// Runs `use` on the names with the table locked, and writes them back when it says that it changed them.
	void with_names(const std::function<bool(std::map<uint16_t, Entry> &)> &use);
};

// The registered window messages and clipboard formats, which share one table.
SharedNames &registered_names();
SharedNames &global_atoms();

}
