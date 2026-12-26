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

LoaderLists::LoaderLists(NativeProcess &process, uint64_t peb, const ModuleSet &modules, const PEModule &entry, PathOf path)
	: process(process), layout(layout_of(entry.image.is_64)), path_of(std::move(path))
{
	if (process.active() || load(peb + layout.pointer * 2) != entry.loaded.base())
		throw std::runtime_error("native loader graph does not match the PEB image");
	if (load(peb + layout.peb_loader))
		throw std::runtime_error("native PEB loader data already exists");
	if (!path_of)
		path_of = [](const PEModule &module) { return from_utf8(module.name); };
	// The program, then the libraries every process has, in the places programs expect them at, then the others.
	std::vector<const PEModule *> listed{&entry};
	const auto kernel_first = [&](std::vector<const PEModule *> &out, std::initializer_list<const char *> names) {
		for (const auto *name : names)
			if (const auto found = modules.all().find(name); found != modules.all().end() && found->second.get() != &entry)
				out.push_back(found->second.get());
	};
	const auto add_new = [](std::vector<const PEModule *> &out, const PEModule *module) {
		if (std::find(out.begin(), out.end(), module) == out.end())
			out.push_back(module);
	};
	kernel_first(listed, {"ntdll.dll", "kernel32.dll", "kernelbase.dll"});
	const size_t kept = listed.size();
	for (const auto &[name, module] : modules.all())
		add_new(listed, module.get());
	std::vector<const PEModule *> start;
	kernel_first(start, {"ntdll.dll", "kernelbase.dll", "kernel32.dll"});
	for (const auto *module : initialization_order(modules, entry))
		if (module->image.characteristics & 0x2000)
			add_new(start, module);
	// Each library is there for the first one that imports it.
	std::map<std::string, const PEModule *> importers;
	for (const auto *module : listed) {
		const std::string *previous = nullptr;
		for (const auto &symbol : module->imports) {
			if (previous && *previous == symbol.module)
				continue;
			previous = &symbol.module;
			auto name = symbol.module;
			std::transform(name.begin(), name.end(), name.begin(), [](char unit) { return unit >= 'A' && unit <= 'Z' ? char(unit + 32) : unit; });
			importers.emplace(std::move(name), module);
		}
	}
	std::vector<std::u16string> paths;
	const size_t heads = rounded(layout.loader_size), entries = heads + hash_buckets * 2 * layout.pointer;
	size_t size = entries;
	for (const auto *module : listed) {
		paths.push_back(path_of(*module));
		size += rounded(layout.entry_size + layout.node_size + layout.notice_size + (paths.back().size() + 1) * 2);
	}
	size = (size + 4095) & ~size_t(4095);
	block = process.map_memory(size, PROT_READ | PROT_WRITE);
	std::vector<uint8_t> bytes(size);
	put(bytes, 0, layout.loader_size, 4);
	put(bytes, 4, 1, 1);
	size_t at = entries;
	for (size_t index = 0; index < listed.size(); ++index) {
		const auto &module = *listed[index];
		const bool library = &module != &entry, asked = !library || module.name == "kernel32.dll";
		const auto importer = importers.find(module.name);
		const auto *parent = asked || module.name == "ntdll.dll" ? nullptr : importer != importers.end() && importer->second != &module ? importer->second : nullptr;
		if (module.name == "kernelbase.dll" && listed.size() > 2 && listed[2]->name == "kernel32.dll")
			parent = listed[2];
		const uint32_t flags = image_dll | notifications_sent | in_lists | in_indexes | in_exception_table | entry_processed | (layout.pointer == 4 || !library ? load_configured : 0) |
			(library ? static_import | attach_called : 0);
		const auto own = describe(module, paths[index], block + at, parent ? parent->loaded.base() : 0, asked ? reason_dynamic : reason_static, flags, index < kept);
		std::copy(own.begin(), own.end(), bytes.begin() + ptrdiff_t(at));
		nodes[&module] = {block + at, 0, library, true};
		at += own.size();
	}
	// Each list is a ring through its head.
	const auto link = [&](uint64_t head, uint32_t member, const std::vector<const PEModule *> &list) {
		uint64_t previous = head;
		for (const auto *module : list) {
			const uint64_t own = nodes.at(module).address + member;
			put(bytes, previous - block, own);
			put(bytes, own - block + layout.pointer, previous);
			previous = own;
		}
		put(bytes, previous - block, head);
		put(bytes, head - block + layout.pointer, previous);
	};
	for (uint32_t list = 0; list < 3; ++list)
		link(block + layout.lists + list * 2 * layout.pointer, list * 2 * layout.pointer, list == 2 ? start : listed);
	std::array<std::vector<const PEModule *>, hash_buckets> buckets;
	for (size_t index = 0; index < listed.size(); ++index)
		buckets[hash_of(file_name(paths[index])) % hash_buckets].push_back(listed[index]);
	for (uint32_t index = 0; index < hash_buckets; ++index)
		link(block + heads + index * 2 * layout.pointer, layout.hash, buckets[index]);
	try {
		process.write_memory(block, bytes);
		// Published only once every link is there.
		store(peb + layout.peb_loader, block);
	} catch (...) {
		process.unmap_memory(block);
		throw;
	}
}

uint64_t LoaderLists::bucket(std::u16string_view path) const
{
	return block + rounded(layout.loader_size) + hash_of(file_name(path)) % hash_buckets * 2 * layout.pointer;
}

void LoaderLists::append(uint64_t head, uint64_t link)
{
	const uint64_t last = load(head + layout.pointer);
	store(link, head);
	store(link + layout.pointer, last);
	store(last, link);
	store(head + layout.pointer, link);
}

// A link the program took out itself has neighbours that no longer name it, or that are gone: they are left as they are.
void LoaderLists::unlink(uint64_t link)
{
	try {
		const uint64_t next = load(link), previous = load(link + layout.pointer);
		if (!next || load(next + layout.pointer) != link || load(previous) != link)
			return;
		store(previous, next);
		store(next + layout.pointer, previous);
	} catch (const std::runtime_error &) {
	}
}

void LoaderLists::change_flags(uint64_t node, uint32_t set, uint32_t cleared)
{
	uint32_t flags = 0;
	const auto bytes = process.read_memory(node + layout.flags, 4);
	std::memcpy(&flags, bytes.data(), 4);
	flags = (flags & ~cleared) | set;
	process.write_memory(node + layout.flags, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(&flags), 4));
}

void LoaderLists::add(const PEModule &module, const PEModule *importer, bool only_mapped)
{
	if (nodes.contains(&module))
		throw std::runtime_error("invalid dynamic native loader module");
	if (process.read_memory(module.loaded.base(), 2) != std::vector<uint8_t>{0x4d, 0x5a})
		throw std::runtime_error("dynamic native loader module is not mapped");
	const auto path = path_of(module);
	const size_t size = (layout.entry_size + layout.node_size + layout.notice_size + (path.size() + 1) * 2 + 4095) & ~size_t(4095);
	const uint64_t address = process.map_memory(size, PROT_READ | PROT_WRITE);
	const uint32_t flags = in_lists | in_indexes | in_exception_table |
		(only_mapped ? 0 : image_dll | entry_processed | (importer ? static_import : 0) | (layout.pointer == 4 ? load_configured : 0));
	try {
		process.write_memory(address, describe(module, path, address, importer ? importer->loaded.base() : 0, importer ? reason_static : reason_dynamic, flags, false));
		for (uint32_t list = 0; list < 2; ++list)
			append(block + layout.lists + list * 2 * layout.pointer, address + list * 2 * layout.pointer);
		append(bucket(path), address + layout.hash);
	} catch (...) {
		process.unmap_memory(address);
		throw;
	}
	nodes[&module] = {address, address, false, false, only_mapped};
}

void LoaderLists::started(const PEModule &module)
{
	const auto found = nodes.find(&module);
	if (found == nodes.end() || found->second.started)
		return;
	append(block + layout.lists + 4 * layout.pointer, found->second.address + 4 * layout.pointer);
	change_flags(found->second.address, attach_called, 0);
	found->second.started = true;
}

void LoaderLists::leaving(const PEModule &module)
{
	const auto found = nodes.find(&module);
	if (found == nodes.end() || !found->second.started)
		return;
	unlink(found->second.address + 4 * layout.pointer);
	found->second.started = false;
}

void LoaderLists::remove(const PEModule &module)
{
	const auto found = nodes.find(&module);
	if (found == nodes.end())
		return;
	if (!found->second.allocation)
		throw std::runtime_error("native loader release requires a dynamic entry");
	leaving(module);
	const auto node = found->second;
	unlink(node.address);
	unlink(node.address + 2 * layout.pointer);
	unlink(node.address + layout.hash);
	nodes.erase(found);
	process.unmap_memory(node.allocation);
}

void LoaderLists::tell(const PEModule &module, uint32_t reason, const Invoke &invoke)
{
	const uint64_t node = nodes.at(&module).address, notice = node + layout.entry_size + layout.node_size;
	std::vector<uint8_t> bytes(layout.notice_size);
	put(bytes, layout.pointer, node + layout.full);
	put(bytes, 2 * layout.pointer, node + layout.name);
	put(bytes, 3 * layout.pointer, module.loaded.base());
	put(bytes, 4 * layout.pointer, module.image.image_size, 4);
	process.write_memory(notice, bytes);
	// A listener may leave, or bring another, as it is told.
	for (const auto &listener : std::vector<Listener>(listeners)) {
		if (std::none_of(listeners.begin(), listeners.end(), [&](const auto &item) { return item.cookie == listener.cookie; }))
			continue;
		const uint64_t arguments[] = {reason, notice, listener.context};
		if (const auto result = invoke(listener.function, arguments); result.stop != NativeStop::returned)
			throw result;
	}
}

void LoaderLists::tell_loaded(const PEModule &module, const Invoke &invoke)
{
	const auto found = nodes.find(&module);
	if (found == nodes.end() || found->second.told || found->second.only_mapped)
		return;
	found->second.told = true;
	tell(module, loaded_notice, invoke);
	if (const auto still = nodes.find(&module); still != nodes.end())
		change_flags(still->second.address, notifications_sent, 0);
}

void LoaderLists::tell_unloaded(const PEModule &module, const Invoke &invoke)
{
	const auto found = nodes.find(&module);
	if (found == nodes.end() || !found->second.told)
		return;
	leaving(module);
	found->second.told = false;
	tell(module, unloaded_notice, invoke);
}

void LoaderLists::register_api(ApiRegistry &registry)
{
	// LdrRegisterDllNotification(flags, function, context, cookie).
	registry.add("LdrRegisterDllNotification", 4, [this](ApiCall &call) {
		if (call.u32(0) || !call[1] || !call[3])
			return call.ret(status_invalid_parameter);
		next_cookie += 0x10;
		call.store_pointer(call[3], next_cookie);
		listeners.push_back({next_cookie, call[1], call[2]});
		call.ret(0);
	});
	registry.add("LdrUnregisterDllNotification", 1, [this](ApiCall &call) {
		call.ret(std::erase_if(listeners, [&](const auto &item) { return item.cookie == call[0]; }) ? 0 : status_dll_not_found);
	});
}

}
