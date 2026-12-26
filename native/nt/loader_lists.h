// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.
#pragma once

#include "loader.h"

#include <array>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace raven {

class ApiRegistry;

// The lists of loaded libraries in the process environment block (PEB_LDR_DATA), which programs of either width walk, and the program's functions
// that are told of libraries that come and go. The links live in the guest: a program that takes a library out of them has it out.
class LoaderLists {
public:
	using PathOf = std::function<std::u16string(const PEModule &)>;
	using Invoke = std::function<NativeResult(uint64_t, std::span<const uint64_t>)>;
	// Every module of the set but those of `apart` is listed, as started. Without `path_of` a module's path is its name.
	LoaderLists(NativeProcess &process, uint64_t peb, const ModuleSet &modules, const PEModule &entry, PathOf path_of = {});
	// A library mapped into the process. `importer` is the one it came with, or null when the program asked for it.
	void add(const PEModule &module, const PEModule *importer = nullptr, bool only_mapped = false);
	// The library has been told that the process is attached to it, or is about to be told that it leaves.
	void started(const PEModule &module);
	void leaving(const PEModule &module);
	// Before the library is unmapped.
	void remove(const PEModule &module);
	bool contains(const PEModule &module) const { return nodes.contains(&module); }
	uint64_t address() const { return block; }
	// Tells the program's functions that the library was loaded or that it is about to go. Throws what stops one of them.
	void tell_loaded(const PEModule &module, const Invoke &invoke);
	void tell_unloaded(const PEModule &module, const Invoke &invoke);
	// LdrRegisterDllNotification and LdrUnregisterDllNotification.
	void register_api(ApiRegistry &registry);

private:
	// Where the fields are at the program's width.
	struct Layout {
		uint32_t pointer, peb_loader, lists, base, entry, size, full, name, flags, count, tls, hash, stamp, node, node_link, parent, original, time, name_hash, reason,
			references, entry_size, node_count, node_state, node_condense, node_size, notice_size, loader_size;
	};
	struct Node {
		uint64_t address = 0;
		// Zero for the libraries the process started with, whose entries share the block of the lists.
		uint64_t allocation = 0;
		bool started = false, told = false, only_mapped = false;
	};
	struct Listener {
		uint64_t cookie, function, context;
	};
	static const Layout &layout_of(bool is_64);
	std::vector<uint8_t> describe(const PEModule &module, const std::u16string &path, uint64_t address, uint64_t parent, uint32_t reason, uint32_t flags, bool first) const;
	void put(std::vector<uint8_t> &bytes, size_t at, uint64_t value, size_t width = 0) const;
	uint64_t load(uint64_t address) const;
	void store(uint64_t address, uint64_t value);
	void append(uint64_t head, uint64_t link);
	void unlink(uint64_t link);
	void change_flags(uint64_t node, uint32_t set, uint32_t cleared);
	uint64_t bucket(std::u16string_view path) const;
	void tell(const PEModule &module, uint32_t reason, const Invoke &invoke);

	NativeProcess &process;
	const Layout &layout;
	PathOf path_of;
	uint64_t block = 0;
	std::map<const PEModule *, Node> nodes;
	std::vector<Listener> listeners;
	uint64_t next_cookie = 0x1000;
};

}
