#pragma once

#include "loaded_image.h"

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace raven {

// The file a module comes from: bytes held in memory, or a read-only mapping of the host file. A mapping shares its pages with every
// process that loads the same library, where reading a library of hundreds of megabytes into each of them cost seconds.
class ModuleBytes {
public:
	ModuleBytes(std::vector<uint8_t> bytes) : owned(std::move(bytes)), view(owned) {}
	// A move keeps the vector's buffer, which the view names; a copy would not.
	ModuleBytes(ModuleBytes &&) = default;
	ModuleBytes &operator=(ModuleBytes &&) = default;
	ModuleBytes(const ModuleBytes &) = delete;
	ModuleBytes &operator=(const ModuleBytes &) = delete;
	static std::optional<ModuleBytes> map(const std::filesystem::path &path);
	operator std::span<const uint8_t>() const { return view; }
	// The host file the bytes were mapped from; empty for bytes made in memory.
	const std::filesystem::path &origin() const { return file; }

private:
	ModuleBytes() = default;
	std::vector<uint8_t> owned;
	std::shared_ptr<const void> mapping;
	std::span<const uint8_t> view;
	std::filesystem::path file;
};

// The exports of a module by name: every name, in byte order as the file must list them, and the place of its export.
class ExportIndex {
public:
	using Entry = std::pair<std::string_view, uint32_t>;
	std::vector<Entry> entries;
	std::vector<Entry>::const_iterator end() const { return entries.end(); }
	std::vector<Entry>::const_iterator find(std::string_view name) const;
	bool contains(std::string_view name) const { return find(name) != end(); }
	uint32_t at(std::string_view name) const;
};

struct PEModule {
	PEModule(std::string name, ModuleBytes bytes, uint64_t base, bool relocated = true);
	// The index of export names views the bytes the module holds, which a copy would not carry along.
	PEModule(const PEModule &) = delete;
	PEModule &operator=(const PEModule &) = delete;
	std::string name;
	ModuleBytes bytes;
	PEImage image;
	LoadedImage loaded;
	std::vector<PEImport> imports;
	std::vector<PEExport> exports;
	// Imports are resolved by name, thousands of them for a large library: the names are viewed in the bytes of the file.
	ExportIndex export_names;
	// How many exports the index covers: a lookup that misses it scans only when exports came after. Exports stand at their ordinal less
	// the first one's, as the address table holds them, and need no index of their own.
	size_t indexed_exports = 0;
	bool runtime_api = false;
	// Whether the library asked not to be told when threads start and end (DisableThreadLibraryCalls).
	bool quiet_threads = false;
	// The host file a library loaded from a folder of the program's came from; empty for the runtime's own and for libraries found by name.
	std::filesystem::path file;
};

// Makes the modules of library files on a thread of its own, in that order, while the caller goes on: a set that adds one of these files
// before it first binds its imports takes the module made here, waits for the one being made, and makes the others itself. A file that
// is not there or not valid is left to whoever adds it, which says what is wrong with it.
void prepare_modules(std::vector<std::pair<std::string, std::filesystem::path>> files);

// Owns module bytes and shared images. Resolves only explicitly supplied modules.
class ModuleSet {
public:
	// Keep a free preferred base; relocate colliding images into graph-owned space.
	// A process loader also excludes its allocations through available.
	PEModule &add(std::string name, ModuleBytes bytes, std::function<bool(uint64_t, uint64_t)> available = {});
	PEModule &add(std::string name, ModuleBytes bytes, uint64_t base);
	// A module made beforehand, at the address it has.
	PEModule &add(std::unique_ptr<PEModule> module);
	// The process loader must release guest mappings and references before erasing an image.
	void remove(const PEModule &module);
	// An image mapped only to be read, as a data file or for its resources: it may have the other width, and nothing resolves through it.
	PEModule &add_data(std::string name, ModuleBytes bytes, std::function<bool(uint64_t, uint64_t)> available = {});
	const std::map<std::string, std::unique_ptr<PEModule>> &all() const;
	// The image that carries the resources of a library the runtime answers for: itself, or the component that has them.
	const PEModule &resource_image(const PEModule &module) const;
	uint64_t resolve(const PEImport &symbol) const;
	std::vector<const PEModule *> resolution_path(const PEImport &symbol) const;
	// What the imports of a module depend on, each dependency once, in the order the imports first reach it: the library an import names,
	// and each library a forwarded export leads to. Kept once found, as the imports of a loaded image stay bound to what they were bound to.
	using Dependencies = std::vector<std::pair<const PEModule *, const PEModule *>>;
	const Dependencies &dependencies(const PEModule &module) const;
	// Binds the imports of every image, or only of the images `which` picks: a library loaded later leaves the import tables of the
	// images already bound as they are, with whatever the program wrote into them since, as Windows does.
	size_t bind_imports(const std::function<bool(const PEModule &)> &which = {});
	// An import of a function its library does not have, of a library the runtime answers for: the program starts, and the loader puts at
	// the import what tells it so if it ever calls the function (see place_absent_imports).
	struct AbsentImport {
		const PEModule *importer;
		uint32_t iat_address;
		std::string library;
		std::string name;
	};
	// Tells the libraries the runtime answers for by name. Without it, as for a library of the program's own, a missing function is an error.
	void set_answered_libraries(std::function<bool(const std::string &)> which) { answered = std::move(which); }
	// Throws what resolve throws, except for a function whose import will be bound as absent.
	void require(const PEImport &symbol) const;
	// Whether no module answers to this name, as an import spells it.
	bool lacks(const std::string &module) const;
	std::vector<AbsentImport> take_absent_imports() { return std::exchange(absent, {}); }
	// Lets imports that name an API set contract resolve through the module that implements it.
	void add_alias(std::string name, std::string target);
	// Lets the exports a runtime library lacks come from another, as forwarders it does not list would: a library of the runtime's that
	// stands in front of another (loaded from the runtime's file of that name, or found by name) passes it every name it does not serve. A
	// library a program brings of its own does not.
	void add_export_fallback(std::string name, std::string backend, std::string front_file);

private:
	std::map<std::string, std::unique_ptr<PEModule>> modules;
	std::map<std::string, std::string> aliases;
	std::map<std::string, std::pair<std::string, std::string>> export_fallbacks;
	std::set<std::string> data_names;
	std::set<std::string> movable_names;
	std::function<bool(const std::string &)> answered;
	std::vector<AbsentImport> absent;
	struct KnownDependencies {
		// The imports they were found for: an image loaded only to be read has its imports dropped after it is added.
		size_t imports = 0;
		Dependencies edges;
	};
	mutable std::map<const PEModule *, KnownDependencies> known_dependencies;
	bool adding_data = false;
	bool bound_any = false;
	uint64_t resolve(std::string module, std::string name, uint32_t ordinal, bool by_ordinal,
		std::set<std::pair<std::string, uint32_t>> &chain, std::vector<const PEModule *> *path = nullptr) const;
};

}
