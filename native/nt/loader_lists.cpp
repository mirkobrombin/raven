// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.
#include "loader_lists.h"

#include "api.h"
#include "providers.h"
#include "text.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <stdexcept>
#include <sys/mman.h>

namespace raven {

namespace {

enum : uint32_t {
	image_dll = 0x4, notifications_sent = 0x8, static_import = 0x20, in_lists = 0x40, in_indexes = 0x80, in_exception_table = 0x200, load_configured = 0x800,
	entry_processed = 0x2000, attach_called = 0x80000,
	reason_static = 0, reason_dynamic = 4, state_ready = 9,
	hash_buckets = 32,
	status_invalid_parameter = 0xc000000d, status_dll_not_found = 0xc0000135,
	loaded_notice = 1, unloaded_notice = 2
};

// The sum Windows finds a library's bucket by: of the upper case name.
uint32_t hash_of(std::u16string_view name)
{
	uint32_t sum = 0;
	for (const auto unit : name)
		sum = sum * 65599 + (unit >= u'a' && unit <= u'z' ? unit - 32 : unit);
	return sum;
}

std::u16string_view file_name(std::u16string_view path)
{
	const auto separator = path.find_last_of(u'\\');
	return separator == path.npos ? path : path.substr(separator + 1);
}

uint32_t time_stamp(const PEModule &module)
{
	const auto image = module.loaded.data();
	uint32_t header = 0, stamp = 0;
	if (image.size() < 0x40)
		return 0;
	std::memcpy(&header, image.data() + 0x3c, 4);
	if (header > image.size() || image.size() - header < 12)
		return 0;
	std::memcpy(&stamp, image.data() + header + 8, 4);
	return stamp;
}

// 100 nanosecond units since 1601.
uint64_t file_time_now()
{
	using units = std::chrono::duration<int64_t, std::ratio<1, 10000000>>;
	return uint64_t(std::chrono::duration_cast<units>(std::chrono::system_clock::now().time_since_epoch()).count()) + 116444736000000000ull;
}

size_t rounded(size_t size) { return (size + 15) & ~size_t(15); }

}

const LoaderLists::Layout &LoaderLists::layout_of(bool is_64)
{
	static constexpr Layout wide{.pointer = 8, .peb_loader = 0x18, .lists = 0x10, .base = 0x30, .entry = 0x38, .size = 0x40, .full = 0x48, .name = 0x58, .flags = 0x68,
		.count = 0x6c, .tls = 0x6e, .hash = 0x70, .stamp = 0x80, .node = 0x98, .node_link = 0xa0, .parent = 0xb8, .original = 0xf8, .time = 0x100, .name_hash = 0x108,
		.reason = 0x10c, .references = 0x114, .entry_size = 0x140, .node_count = 0x18, .node_state = 0x38, .node_condense = 0x40, .node_size = 0x50, .notice_size = 0x30,
		.loader_size = 0x58};
	static constexpr Layout narrow{.pointer = 4, .peb_loader = 0x0c, .lists = 0x0c, .base = 0x18, .entry = 0x1c, .size = 0x20, .full = 0x24, .name = 0x2c, .flags = 0x34,
		.count = 0x38, .tls = 0x3a, .hash = 0x3c, .stamp = 0x44, .node = 0x50, .node_link = 0x54, .parent = 0x60, .original = 0x80, .time = 0x88, .name_hash = 0x90,
		.reason = 0x94, .references = 0x9c, .entry_size = 0xb0, .node_count = 0x0c, .node_state = 0x20, .node_condense = 0x24, .node_size = 0x30, .notice_size = 0x20,
		.loader_size = 0x30};
	return is_64 ? wide : narrow;
}

void LoaderLists::put(std::vector<uint8_t> &bytes, size_t at, uint64_t value, size_t width) const
{
	std::memcpy(bytes.data() + at, &value, width ? width : layout.pointer);
}

uint64_t LoaderLists::load(uint64_t address) const
{
	uint64_t value = 0;
	const auto bytes = process.read_memory(address, layout.pointer);
	std::memcpy(&value, bytes.data(), bytes.size());
	return value;
}

void LoaderLists::store(uint64_t address, uint64_t value)
{
	process.write_memory(address, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(&value), layout.pointer));
}

// A library's entry, the node of its dependencies, room for what its listeners are given, and the text of its path.
std::vector<uint8_t> LoaderLists::describe(const PEModule &module, const std::u16string &path, uint64_t address, uint64_t parent, uint32_t reason, uint32_t flags,
	bool first) const
{
	const size_t node = layout.entry_size, notice = node + layout.node_size, text = notice + layout.notice_size;
	std::vector<uint8_t> bytes(rounded(text + (path.size() + 1) * 2));
	const auto name = file_name(path);
	const uint64_t base = module.loaded.base();
	put(bytes, layout.base, base);
	put(bytes, layout.entry, module.image.entry ? base + module.image.entry : 0);
	put(bytes, layout.size, module.image.image_size, 4);
	const auto counted = [&](size_t at, size_t from) {
		put(bytes, at, (path.size() - from) * 2, 2);
		put(bytes, at + 2, (path.size() - from + 1) * 2, 2);
		put(bytes, at + layout.pointer, address + text + from * 2);
	};
	counted(layout.full, 0);
	counted(layout.name, path.size() - name.size());
	std::memcpy(bytes.data() + text, path.data(), path.size() * 2);
	put(bytes, layout.flags, flags, 4);
	// The old count of references: only whether the library stays for good is told.
	put(bytes, layout.count, first ? 0xffff : 6, 2);
	put(bytes, layout.tls, module.image.directories[9].address ? 0xffff : 0, 2);
	put(bytes, layout.stamp, time_stamp(module), 4);
	put(bytes, layout.node, address + node);
	put(bytes, layout.parent, parent);
	put(bytes, layout.original, module.image.image_base);
	put(bytes, layout.time, file_time_now(), 8);
	put(bytes, layout.name_hash, hash_of(name), 4);
	put(bytes, layout.reason, reason, 4);
	put(bytes, layout.references, 1, 4);
	for (const auto &[from, to] : {std::pair<size_t, size_t>{node, layout.node_link}, {layout.node_link, node}}) {
		put(bytes, from, address + to);
		put(bytes, from + layout.pointer, address + to);
	}
	put(bytes, node + layout.node_count, first ? 0xffffffff : 1, 4);
	put(bytes, node + layout.node_state, state_ready, 4);
	return bytes;
}
