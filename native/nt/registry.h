#pragma once

#include <cstring>
#include <algorithm>
#include <sys/types.h>
#include <functional>
#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace raven {

// Win32 registry state shared by every guest handle. Status values are Win32 error codes.
class NativeRegistry {
public:
	// A registry that never touches the host file system.
	NativeRegistry() = default;
	// Loads the hive file when present. Each change is appended to it as a record, which every process of the prefix reads after what it
	// read before; the file is written again whole, atomically, once the records outgrow the hive they change.
	explicit NativeRegistry(std::filesystem::path file);
	// Reads a hive on a thread of its own while the start goes on; the registry made for the same file in this process takes what was read
	// and waits for the thread, which has ended once the registry is there.
	static void read_ahead(std::filesystem::path file);
	uint32_t create(uint64_t parent, std::u16string_view path, uint64_t &key, uint32_t &disposition);
	uint32_t open(uint64_t parent, std::u16string_view path, uint64_t &key);
	uint32_t close(uint64_t key);
	// Where key handle values come from: a program's registry keys and kernel objects share one handle space when this names its source.
	// The release gives a closed key's value back to that space.
	void set_allocator(std::function<uint64_t()> allocator, std::function<void(uint64_t)> releaser = {})
	{
		allocate = std::move(allocator);
		release = std::move(releaser);
	}
	uint32_t query(uint64_t key, std::u16string_view name, uint32_t &type, std::vector<uint8_t> &data) const;
	uint32_t set(uint64_t key, std::u16string_view name, uint32_t type, std::span<const uint8_t> data);
	size_t handles() const { const std::lock_guard guarded(guard); return open_keys.size(); }
	// Enumeration, deletion and statistics for the advapi32 surface; names sort case-insensitively like the real hive.
	uint32_t remove_key(uint64_t parent, std::u16string_view path);
	uint32_t remove_value(uint64_t key, std::u16string_view name);
	// A key with everything below it; an empty path empties the open key of its subkeys and values but keeps it.
	uint32_t remove_tree(uint64_t parent, std::u16string_view path);
	uint32_t enum_key(uint64_t key, uint32_t index, std::u16string &name) const;
	uint32_t enum_value(uint64_t key, uint32_t index, std::u16string &name, uint32_t &type, std::vector<uint8_t> &data) const;
	struct Info {
		uint32_t subkeys = 0, longest_subkey = 0, values = 0, longest_name = 0, longest_data = 0;
		// The key's full path as the hive shows it, starting with its predefined root name.
		std::u16string path;
	};
	uint32_t info(uint64_t key, Info &result) const;
	// A hive only this process sees, through the keys opened from the one it gives. The first call for a name fills it; the last of its keys
	// closed, or the end of the process, takes it away, after `store` was given its first key when anything in it changed.
	uint32_t open_private(const std::u16string &name, const std::function<uint32_t(uint64_t)> &fill, std::function<void(uint64_t)> store, uint64_t &key);
	// Stores the private hives that changed.
	void flush_private();
	// Ends the use of the registry as the process ends, also when its memory is left to the system.
	void leave();
	~NativeRegistry() { leave(); }
	// RegOverridePredefKey: a predefined root of this process stands for an open key until the override is removed with key 0.
	uint32_t override_root(uint64_t root, uint64_t key);
	// A path from `parent` as the 32-bit view of the classes has it: CLSID, Interface and the other class keys Windows keeps for each
	// width are under Wow6432Node there.
	std::u16string narrow_classes(uint64_t parent, std::u16string path) const;
	// A hive file as it is, without what the registry of a process adds to it, to compare two by.
	static std::unique_ptr<NativeRegistry> read(std::filesystem::path file);
	// The keys this hive, as its file is by now, has over an earlier one, and those whose values are others: by their full path in upper
	// case and in its order.
	struct Changes {
		std::vector<std::u16string> made, changed;
	};
	Changes changes_since(const NativeRegistry &earlier) const;
	// A layer over the hive: a change to a key the program does not own goes to a hive file of the program's own, read over the shared
	// one, so that the program sees it and no other program does. The program an installation recorded gets its layer by itself.
	void set_layer(std::filesystem::path layer, std::function<bool(std::u16string_view)> owns, std::function<void(std::u16string_view)> claim);

private:
	// Every call holds it, so the host serves registry calls of several threads at once, beside the turn as well. It is taken again by a
	// call made from inside another (seeding, the layer), and before the handle space's own lock, never after it.
	mutable std::recursive_mutex guard;
	struct Value { std::u16string name; uint32_t type; std::vector<uint8_t> data; };
	struct Key { std::u16string path; std::map<std::u16string, Value> values; bool given = false; };
	std::filesystem::path file, layer_file;
	std::function<bool(std::u16string_view)> layer_owns;
	std::function<void(std::u16string_view)> layer_claim;
	// What the hive file looked like when it was last read or written; another process that changed it makes the next call read it again.
	struct Stamp {
		long long seconds = -1, nanoseconds = 0;
		long long size = -1, inode = -1;
		bool operator==(const Stamp &other) const = default;
	};
	mutable Stamp stamp, layer_stamp;
	static Stamp stamp_of(const std::filesystem::path &path);
	static Stamp stamp_of(int descriptor);
	Stamp current_stamp() const { return stamp_of(file); }
	// A file changes are appended to, kept open from one change to the next while the path still names it. A child the runtime forks
	// opens its own, as a lock on the parent's would be the parent's too.
	struct Log {
		int descriptor = -1;
		pid_t owner = 0;
		long long file = 0;
		Log() = default;
		Log(const Log &) = delete;
		Log &operator=(const Log &) = delete;
		~Log() { close(); }
		bool opened(long long inode) const;
		int open(const std::filesystem::path &path, long long inode);
		void close();
	};
	Log log, layer_log;
	void replay_layer();
	void refresh() const;
	// Orders paths as comparing their characters one by one does, four at a time: paths of one part of the registry begin alike for long.
	struct PathOrder {
		using is_transparent = void;
		bool operator()(std::u16string_view left, std::u16string_view right) const
		{
			const size_t common = std::min(left.size(), right.size());
			size_t at = 0;
			for (uint64_t first, second; at + 4 <= common; at += 4) {
				std::memcpy(&first, left.data() + at, sizeof(first));
				std::memcpy(&second, right.data() + at, sizeof(second));
				if (first != second)
					break;
			}
			while (at < common && left[at] == right[at])
				++at;
			return at < common ? left[at] < right[at] : left.size() < right.size();
		}
	};
	// The keys by folded path, with a count of the times one was added or removed, which says whether what was found among them still holds.
	class KeyTable : private std::map<std::u16string, Key, PathOrder> {
		using Table = std::map<std::u16string, Key, PathOrder>;
	public:
		using Table::iterator, Table::at, Table::begin, Table::end, Table::find, Table::contains, Table::lower_bound;
		uint64_t changes = 0;
		template<typename... Arguments>
		auto emplace(Arguments &&...arguments) { ++changes; return Table::emplace(std::forward<Arguments>(arguments)...); }
		template<typename... Arguments>
		auto emplace_hint(Arguments &&...arguments) { ++changes; return Table::emplace_hint(std::forward<Arguments>(arguments)...); }
		template<typename... Arguments>
		auto try_emplace(Arguments &&...arguments) { ++changes; return Table::try_emplace(std::forward<Arguments>(arguments)...); }
		template<typename... Arguments>
		auto erase(Arguments &&...arguments) { ++changes; return Table::erase(std::forward<Arguments>(arguments)...); }
		void clear() { ++changes; Table::clear(); }
	};
	KeyTable keys;
	std::map<uint64_t, std::u16string> open_keys;
	std::map<uint64_t, std::u16string> overrides;
	struct PrivateHive {
		std::function<void(uint64_t)> store;
		bool changed = false;
	};
	std::map<std::u16string, PrivateHive> private_hives;
	PrivateHive *private_hive_of(std::u16string_view folded);
	void store_private(const std::u16string &root, PrivateHive &hive);
	void drop_unused_private();
	// Forgets every key but those of the private hives, which no file of the prefix holds.
	void clear_shared();
	uint64_t next = 0x300;
	std::function<uint64_t()> allocate;
	std::function<void(uint64_t)> release;
	uint64_t new_key_handle()
	{
		if (allocate)
			return allocate();
		if (next > UINT32_MAX - 4)
			return 0;
		const auto value = next;
		next += 4;
		return value;
	}
	// Gives the 32-bit view its own copy of the classes of a hive from when both widths shared them; true when the hive changed.
	bool split_classes();
	bool resolve(uint64_t parent, std::u16string_view path, std::u16string &folded, std::u16string &display) const;
	// The names of the immediate subkeys of a folded key path, in key order. A program lists a key by asking for one subkey after the
	// other, so those of the last key asked for are kept until a key is added or removed.
	const std::vector<std::u16string> &children(const std::u16string &folded) const;
	struct Children {
		std::u16string folded;
		uint64_t changes = UINT64_MAX;
		std::vector<std::u16string> names;
	};
	mutable Children listed;
	void save() const;
	void load();
	struct Ahead;
	static Ahead *ahead;
	// Takes the keys read ahead, if they are this file's.
	bool take_ahead();
	// The hive file's records from `from` on: each applies to the keys in the order the file holds them. The size read is returned.
	long long replay(long long from);
	void apply(std::string_view record);
	// Applies whole lines of records and returns how many bytes they took.
	size_t apply_lines(std::string_view records);
	// The key the last record named, by its path as the file spells it: a key's values follow it in the file, and each would otherwise
	// look the same long path up again. Forgotten as a replay begins and when a record deletes keys.
	std::string recent_path;
	KeyTable::iterator recent_key;
	// Appends the records of one change under the prefix's lock, after reading what other processes appended first.
	// The key the change is to decides which file holds it, when the hive has a layer.
	void journal(const std::string &records, std::u16string_view folded);
	mutable long long loaded = 0, compacted = 0;
	// The values Windows ships in its hive that programs read to learn where they are and what they run on; added when a hive lacks them.
	void seed();
	void register_runtime_classes();
	void register_media_transforms(const std::function<void(uint64_t, const char16_t *, std::u16string_view)> &store);
	void register_animation_classes();
	using value_store = std::function<void(uint64_t, const char16_t *, std::u16string_view)>;
	using text_values = std::initializer_list<std::pair<const char16_t *, std::u16string_view>>;
	void register_data_access(const value_store &store);
	void register_web_classes(const value_store &store);
	void register_shell_classes(const value_store &store);
	void register_network_classes(const value_store &store);
	void register_versioned_classes(const value_store &store, const char16_t *library, const char16_t *model,
		std::span<const std::pair<const char16_t *, const char16_t *>> classes);
	void register_update_classes(const value_store &store);
	void register_management_classes(const value_store &store);
	// Writes a key with its values unless it is there: one of the machine when the path begins with SOFTWARE, one of the classes otherwise.
	void describe(const value_store &store, const std::u16string &path, const text_values &values);
	// Whether there is a key at this path below its root's name.
	bool holds(const std::u16string &path) const;
	void register_event_logs();
	// The time zones, whose keys are made when a program first looks for them and are never written down: what they say comes with the
	// runtime and the system. Any key a program keeps there itself is one like all others.
	void show_time_zones(std::u16string_view folded);
	void add_time_zones();
	bool zones_shown = false;
	// The records that write down a key given so far without any, as the key becomes one like all others.
	static std::string keep(Key &key);
	void register_system_environment();
	bool seeding = false;
};

// The path a program means by a key below a predefined root, in the view of the registry its width and the access it asks for give.
std::u16string registry_view(const NativeRegistry &hive, bool wow64, uint64_t parent, std::u16string path, uint32_t access);

// The roots of the App-V packages that Click-to-Run registers, one value named after each root under HKLM\Software\Microsoft\AppVISV.
std::vector<std::u16string> virtual_package_roots(NativeRegistry &registry);

}
