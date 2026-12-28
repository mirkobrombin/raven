#include "module_set.h"

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <condition_variable>
#include <csignal>
#include <fcntl.h>
#include <mutex>
#include <stdexcept>
#include <sys/mman.h>
#include <sys/stat.h>
#include <system_error>
#include <thread>
#include <unistd.h>

namespace raven {

// A library that is there and lacks the function asked for.
struct MissingExport : std::runtime_error {
	MissingExport(std::string library, const std::string &symbol)
		: std::runtime_error("missing PE export: " + library + "!" + symbol), library(std::move(library)) {}
	std::string library;
};

static std::string module_name(std::string name)
{
	// An import may name its library by a path relative to the folders searched, as a protected game imports Core/Activation64.dll; the
	// module it loads is known by its file name, as Windows lists it.
	if (const auto slash = name.find_last_of("/\\"); slash != name.npos && slash != 0 && name.find(':') == name.npos)
		name.erase(0, slash + 1);
	if (name.empty() || name == "." || name == "..")
		throw std::runtime_error("invalid module identity");
	for (auto &character : name) {
		if (character == '/' || character == '\\' || character == ':' || static_cast<unsigned char>(character) < 32)
			throw std::runtime_error("module identity must be a basename");
		if (character >= 'A' && character <= 'Z')
			character = static_cast<char>(character + ('a' - 'A'));
	}
	if (name.find('.') == std::string::npos)
		name += ".dll";
	return name;
}

std::optional<ModuleBytes> ModuleBytes::map(const std::filesystem::path &path)
{
	const int descriptor = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
	if (descriptor < 0)
		return std::nullopt;
	struct stat status{};
	void *address = MAP_FAILED;
	if (::fstat(descriptor, &status) == 0 && status.st_size > 0)
		address = ::mmap(nullptr, size_t(status.st_size), PROT_READ, MAP_PRIVATE, descriptor, 0);
	// The caller reports why the file could not be mapped; closing the descriptor must not change the reason.
	const int reason = errno;
	::close(descriptor);
	if (address == MAP_FAILED) {
		errno = reason;
		return std::nullopt;
	}
	const size_t size = size_t(status.st_size);
	ModuleBytes result;
	result.mapping = std::shared_ptr<const void>(address, [size](const void *mapped) { ::munmap(const_cast<void *>(mapped), size); });
	result.view = {static_cast<const uint8_t *>(address), size};
	result.file = path;
	return result;
}

std::vector<ExportIndex::Entry>::const_iterator ExportIndex::find(std::string_view name) const
{
	const auto found = std::lower_bound(entries.begin(), entries.end(), name, [](const Entry &entry, std::string_view wanted) { return entry.first < wanted; });
	return found != entries.end() && found->first == name ? found : entries.end();
}

uint32_t ExportIndex::at(std::string_view name) const
{
	const auto found = find(name);
	if (found == entries.end())
		throw std::out_of_range("a module does not export " + std::string(name));
	return found->second;
}

PEModule::PEModule(std::string name, ModuleBytes bytes, uint64_t base, bool relocated)
	: name(std::move(name)), bytes(std::move(bytes)), image(std::span<const uint8_t>(this->bytes)), loaded(image, base, relocated),
	imports(image.il_only() ? std::vector<PEImport>{} : image.imports())
{
	exports = image.exports(&export_names.entries);
	indexed_exports = exports.size();
	// The C runtime is one file for both of its libraries: what msvcrt.dll answers unlike the Universal CRT is exported with this in front.
	constexpr std::string_view own = "raven_msvcrt_";
	if (this->name == "msvcrt.dll")
		for (const auto &[export_name, index] : export_names.entries)
			if (export_name.starts_with(own))
				if (const auto common = export_names.find(export_name.substr(own.size())); common != export_names.end())
					export_names.entries[size_t(common - export_names.entries.begin())].second = index;
}

// A file that is not a valid image is named in the error, so the one at fault can be found among a program's libraries.
static PEImage named_image(const std::string &name, std::span<const uint8_t> bytes)
{
	try {
		return PEImage(bytes);
	} catch (const std::runtime_error &error) {
		throw std::runtime_error(name + ": " + error.what());
	}
}

namespace {

// The modules made ahead (prepare_modules).
struct Preparation {
	enum class State { waiting, making, made, taken };
	struct Item {
		std::string name;
		std::filesystem::path path;
		State state = State::waiting;
		std::unique_ptr<PEModule> module;
	};
	std::vector<Item> items;
	std::mutex mutex;
	std::condition_variable changed;
	const pid_t owner = ::getpid();
	std::thread maker;

	void make()
	{
		for (auto &item : items) {
			{
				std::lock_guard lock(mutex);
				if (item.state != State::waiting)
					continue;
				item.state = State::making;
			}
			std::unique_ptr<PEModule> module;
			try {
				if (auto bytes = ModuleBytes::map(item.path)) {
					const uint64_t base = PEImage(*bytes).image_base;
					module = std::make_unique<PEModule>(item.name, std::move(*bytes), base);
				}
			} catch (const std::exception &) {
			}
			std::lock_guard lock(mutex);
			item.module = std::move(module);
			item.state = State::made;
			changed.notify_all();
		}
	}
};

// Never freed by a process that ends before it binds its imports: the thread is left to the system.
Preparation *preparation = nullptr;

std::unique_ptr<PEModule> take_prepared(const std::string &name, const std::filesystem::path &path)
{
	// A process forked since has no such thread.
	if (!preparation || path.empty() || preparation->owner != ::getpid())
		return nullptr;
	std::unique_lock lock(preparation->mutex);
	const auto item = std::find_if(preparation->items.begin(), preparation->items.end(), [&](const auto &each) { return each.name == name && each.path == path; });
	if (item == preparation->items.end())
		return nullptr;
	preparation->changed.wait(lock, [&] { return item->state != Preparation::State::making; });
	item->state = Preparation::State::taken;
	return std::move(item->module);
}

// Ends the thread, before a warm host forks, and gives back what no set took.
void end_preparation()
{
	if (!preparation || preparation->owner != ::getpid())
		return;
	{
		std::lock_guard lock(preparation->mutex);
		for (auto &item : preparation->items)
			if (item.state == Preparation::State::waiting)
				item.state = Preparation::State::taken;
	}
	preparation->maker.join();
	delete std::exchange(preparation, nullptr);
}

}

void prepare_modules(std::vector<std::pair<std::string, std::filesystem::path>> files)
{
	if (preparation)
		return;
	auto made = std::make_unique<Preparation>();
	for (auto &[name, path] : files) {
		auto &item = made->items.emplace_back();
		item.name = module_name(std::move(name));
		item.path = std::move(path);
	}
	// The runtime's signals are for the threads that expect them.
	sigset_t all, before;
	::sigfillset(&all);
	::pthread_sigmask(SIG_SETMASK, &all, &before);
	try {
		made->maker = std::thread([working = made.get()] { working->make(); });
		preparation = made.release();
	} catch (const std::system_error &) {
	}
	::pthread_sigmask(SIG_SETMASK, &before, nullptr);
}

PEModule &ModuleSet::add(std::string name, ModuleBytes bytes, std::function<bool(uint64_t, uint64_t)> available)
{
	const PEImage image = named_image(name, bytes);
	const uint64_t limit = image.is_64 ? 0x800000000000ULL : 0x100000000ULL;
	uint64_t base = image.image_base;
	if (!base || base % 65536 || base >= limit || image.image_size > limit - base)
		throw std::runtime_error("invalid guest image base");
	const auto overlap_for = [&](uint64_t candidate, uint64_t size, const PEModule *skip = nullptr) {
		for (const auto &[key, previous] : modules) {
			if (previous.get() == skip)
				continue;
			const uint64_t start = previous->loaded.base();
			const uint64_t end = start + previous->loaded.data().size();
			if (candidate < end && start < candidate + size)
				return (end + 65535) & ~uint64_t(65535);
		}
		if (available && !available(candidate, size))
			return candidate + 65536;
		return uint64_t(0);
	};
	const auto has_relocs = [](const PEImage &candidate) {
		return !(candidate.characteristics & 1) && candidate.directories[5].address && candidate.directories[5].size;
	};
	const bool needs_relocs = image.entry || image.directories[1].address || image.directories[9].address || image.directories[13].address;
	if (!adding_data && !available && !bound_any && !has_relocs(image) && needs_relocs && overlap_for(base, image.image_size)) {
		std::vector<PEModule *> blockers;
		bool all_movable = true;
		for (const auto &[key, previous] : modules) {
			const uint64_t start = previous->loaded.base();
			const uint64_t end = start + previous->loaded.data().size();
			if (base < end && start < base + image.image_size) {
				if (!movable_names.contains(key)) {
					all_movable = false;
					break;
				}
				blockers.push_back(previous.get());
			}
		}
		if (all_movable && !blockers.empty()) {
			for (auto *blocker : blockers) {
				uint64_t moved = blocker->image.is_64 ? 0x180000000ULL : 0x10000000ULL;
				for (;;) {
					if (moved >= limit || blocker->image.image_size > limit - moved)
						throw std::runtime_error("no guest address available for PE module");
					if (moved < base + image.image_size && base < moved + blocker->image.image_size) {
						moved = (base + image.image_size + 65535) & ~uint64_t(65535);
						continue;
					}
					const uint64_t next = overlap_for(moved, blocker->image.image_size, blocker);
					if (!next)
						break;
					moved = next;
				}
				blocker->loaded = LoadedImage(blocker->image, moved, true);
			}
		}
	}
	if (overlap_for(base, image.image_size)) {
		base = image.is_64 ? 0x180000000ULL : 0x10000000ULL;
		for (;;) {
			if (base >= limit || image.image_size > limit - base)
				throw std::runtime_error("no guest address available for PE module");
			const uint64_t next = overlap_for(base, image.image_size);
			if (!next)
				break;
			base = next;
		}
	}
	auto &result = add(std::move(name), std::move(bytes), base);
	if (!adding_data && has_relocs(result.image))
		movable_names.insert(result.name);
	return result;
}

PEModule &ModuleSet::add(std::string name, ModuleBytes bytes, uint64_t base)
{
	name = module_name(std::move(name));
	if (modules.contains(name))
		throw std::runtime_error("duplicate PE module: " + name);
	named_image(name, bytes);
	// A module that cannot be placed is named in the error, like one that is not a valid image.
	auto module = adding_data ? nullptr : take_prepared(name, bytes.origin());
	try {
		if (module)
			module->loaded.move(module->image, base);
		else
			module = std::make_unique<PEModule>(name, std::move(bytes), base, !adding_data);
	} catch (const std::runtime_error &error) {
		throw std::runtime_error(name + ": " + error.what());
	}
	return add(std::move(module));
}

PEModule &ModuleSet::add(std::unique_ptr<PEModule> module)
{
	const std::string name = module->name;
	const uint64_t base = module->loaded.base();
	if (name != module_name(name) || modules.contains(name))
		throw std::runtime_error("duplicate PE module: " + name);
	for (const auto &[key, previous] : modules) {
		if (base < previous->loaded.base() + previous->loaded.data().size() &&
			previous->loaded.base() < base + module->loaded.data().size())
			throw std::runtime_error("overlapping PE module addresses: " + name + " and " + key);
		if (module->image.is_64 != previous->image.is_64 && !adding_data && !data_names.contains(key))
			throw std::runtime_error("mixed PE32/PE64 module graph");
	}
	auto &result = *module;
	modules.emplace(name, std::move(module));
	return result;
}

PEModule &ModuleSet::add_data(std::string name, ModuleBytes bytes, std::function<bool(uint64_t, uint64_t)> available)
{
	adding_data = true;
	try {
		auto &module = add(std::move(name), std::move(bytes), std::move(available));
		adding_data = false;
		data_names.insert(module.name);
		return module;
	} catch (...) {
		adding_data = false;
		throw;
	}
}

void ModuleSet::add_export_fallback(std::string name, std::string backend, std::string front_file)
{
	export_fallbacks[module_name(std::move(name))] = {module_name(std::move(backend)), module_name(std::move(front_file))};
}

void ModuleSet::add_alias(std::string name, std::string target)
{
	name = module_name(std::move(name));
	target = module_name(std::move(target));
	if (modules.contains(name) || !modules.contains(target))
		throw std::runtime_error("module alias needs a free name and a loaded target");
	aliases[name] = target;
}

const std::map<std::string, std::unique_ptr<PEModule>> &ModuleSet::all() const { return modules; }

const PEModule &ModuleSet::resource_image(const PEModule &module) const
{
	if (!module.runtime_api || module.image.directories[2].address || !module.name.ends_with("shell32.dll"))
		return module;
	const auto component = modules.find("raven-shell.dll");
	return component == modules.end() ? module : *component->second;
}

void ModuleSet::remove(const PEModule &module)
{
	const auto found = modules.find(module.name);
	if (found == modules.end() || found->second.get() != &module)
		throw std::runtime_error("PE removal requires an owned module");
	data_names.erase(found->first);
	movable_names.erase(found->first);
	known_dependencies.clear();
	modules.erase(found);
}

uint64_t ModuleSet::resolve(const PEImport &symbol) const
{
	std::set<std::pair<std::string, uint32_t>> chain;
	return resolve(symbol.module, symbol.name, symbol.ordinal, symbol.by_ordinal, chain);
}

std::vector<const PEModule *> ModuleSet::resolution_path(const PEImport &symbol) const
{
	std::set<std::pair<std::string, uint32_t>> chain;
	std::vector<const PEModule *> path;
	// An import bound as absent still depends on the library that lacks the function.
	try {
		resolve(symbol.module, symbol.name, symbol.ordinal, symbol.by_ordinal, chain, &path);
	} catch (const MissingExport &missing) {
		if (!answered || !answered(missing.library))
			throw;
	}
	return path;
}

const ModuleSet::Dependencies &ModuleSet::dependencies(const PEModule &module) const
{
	const auto known = known_dependencies.find(&module);
	if (known != known_dependencies.end() && known->second.imports == module.imports.size())
		return known->second.edges;
	KnownDependencies found{module.imports.size(), {}};
	std::set<Dependencies::value_type> seen;
	for (const auto &symbol : module.imports) {
		const PEModule *from = &module;
		for (const auto *to : resolution_path(symbol)) {
			if (seen.emplace(from, to).second)
				found.edges.emplace_back(from, to);
			from = to;
		}
	}
	return (known_dependencies[&module] = std::move(found)).edges;
}

uint64_t ModuleSet::resolve(std::string module, std::string name, uint32_t ordinal, bool by_ordinal,
	std::set<std::pair<std::string, uint32_t>> &chain, std::vector<const PEModule *> *path) const
{
	module = module_name(std::move(module));
	if (const auto alias = aliases.find(module); alias != aliases.end() && !modules.contains(module))
		module = alias->second;
	const auto found = modules.find(module);
	if (found == modules.end())
		throw std::runtime_error("missing PE module: " + module);
	const auto &target = *found->second;
	if (path)
		path->push_back(&target);
	auto exported = target.exports.end();
	// An index entry still names its export, and an export added after the module was built is found by a scan of the table.
	const bool complete = target.indexed_exports == target.exports.size();
	if (by_ordinal) {
		const uint64_t slot = target.exports.empty() ? 0 : uint64_t(ordinal) - target.exports.front().ordinal;
		if (!target.exports.empty() && ordinal >= target.exports.front().ordinal && slot < target.exports.size() &&
			target.exports[size_t(slot)].ordinal == ordinal)
			exported = target.exports.begin() + std::ptrdiff_t(slot);
		else
			exported = std::find_if(target.exports.begin(), target.exports.end(), [&](const auto &entry) { return entry.ordinal == ordinal; });
	} else if (const auto named = target.export_names.find(name); complete && named != target.export_names.end())
		exported = target.exports.begin() + std::ptrdiff_t(named->second);
	else if (!complete)
		exported = std::find_if(target.exports.begin(), target.exports.end(), [&](const auto &entry) {
			return std::find(entry.names.begin(), entry.names.end(), name) != entry.names.end();
		});
	if (exported == target.exports.end() || !exported->address) {
		if (const auto fallback = export_fallbacks.find(module); fallback != export_fallbacks.end() &&
			(target.file.empty() || module_name(target.file.filename().string()) == fallback->second.second))
			return resolve(fallback->second.first, std::move(name), ordinal, by_ordinal, chain, path);
		throw MissingExport(module, by_ordinal ? "#" + std::to_string(ordinal) : name);
	}
	if (!chain.emplace(module, exported->ordinal).second || chain.size() > 256)
		throw std::runtime_error("cyclic or excessive PE forwarder chain");
	if (exported->forwarder.empty())
		return target.loaded.base() + exported->address;
	const auto separator = exported->forwarder.rfind('.');
	if (separator == std::string::npos || separator == 0 || separator + 1 == exported->forwarder.size())
		throw std::runtime_error("invalid PE forwarder: " + exported->forwarder);
	const auto forwarded_name = exported->forwarder.substr(separator + 1);
	uint32_t forwarded_ordinal = 0;
	const bool forwarded_by_ordinal = forwarded_name[0] == '#';
	if (forwarded_by_ordinal) {
		const char *begin = forwarded_name.data() + 1;
		const char *end = forwarded_name.data() + forwarded_name.size();
		const auto parsed = std::from_chars(begin, end, forwarded_ordinal);
		if (parsed.ec != std::errc{} || parsed.ptr != end)
			throw std::runtime_error("invalid PE forwarder ordinal");
	}
	return resolve(exported->forwarder.substr(0, separator), forwarded_name,
		forwarded_ordinal, forwarded_by_ordinal, chain, path);
}

bool ModuleSet::lacks(const std::string &module) const
{
	const auto name = module_name(module);
	if (modules.contains(name))
		return false;
	const auto alias = aliases.find(name);
	return alias == aliases.end() || !modules.contains(alias->second);
}

void ModuleSet::require(const PEImport &symbol) const
{
	try {
		resolve(symbol);
	} catch (const MissingExport &missing) {
		if (!answered || !answered(missing.library))
			throw;
	}
}

size_t ModuleSet::bind_imports(const std::function<bool(const PEModule &)> &which)
{
	if (!which)
		end_preparation();
	struct Binding { PEModule *module; uint32_t address; size_t width; uint64_t value; };
	std::vector<Binding> bindings;
	// Every import that cannot be resolved is reported at once, the first one leading, so that a graph is fixed in one pass.
	std::vector<std::string> unresolved, labels;
	std::vector<AbsentImport> lacking;
	for (const auto &[name, module] : modules) {
		if (which && !which(*module))
			continue;
		const size_t width = module->image.is_64 ? 8 : 4;
		for (const auto &symbol : module->imports) {
			uint64_t value = 0;
			try {
				value = resolve(symbol);
			} catch (const std::runtime_error &failure) {
				if (std::string_view(failure.what()).starts_with("missing PE ")) {
					const auto label = symbol.by_ordinal ? "#" + std::to_string(symbol.ordinal) : symbol.name;
					if (const auto *missing = dynamic_cast<const MissingExport *>(&failure); missing && answered && answered(missing->library)) {
						lacking.push_back({module.get(), symbol.iat_address, symbol.module, label});
						continue;
					}
					unresolved.emplace_back(failure.what());
					labels.push_back(symbol.module + "!" + label);
					continue;
				}
				throw;
			}
			if (width == 4 && value > UINT32_MAX)
				throw std::runtime_error("PE32 import target exceeds address space");
			// Import addresses must occupy actual headers or section bytes, not image holes.
			for (size_t byte = 0; byte < width; ++byte) {
				const uint64_t address = uint64_t(symbol.iat_address) + byte;
				const bool mapped = address < module->image.headers_size ||
					std::any_of(module->image.sections.begin(), module->image.sections.end(), [&](const auto &section) {
						return address >= section.address && address < uint64_t(section.address) +
							std::max(section.virtual_size, section.file_size);
					});
				if (!mapped)
					throw std::runtime_error("PE IAT targets an image hole: " + name);
			}
			bindings.push_back({module.get(), symbol.iat_address, width, value});
		}
	}
	if (!unresolved.empty()) {
		std::string message = unresolved.front();
		if (unresolved.size() > 1) {
			message += " (all unresolved:";
			for (size_t index = 0; index < labels.size() && index < 400; ++index)
				message += " " + labels[index];
			message += labels.size() > 400 ? " ...)" : ")";
		}
		throw std::runtime_error(message);
	}
	// Commit only after every import resolves; failed binding leaves all images unchanged.
	bound_any = true;
	absent.insert(absent.end(), std::make_move_iterator(lacking.begin()), std::make_move_iterator(lacking.end()));
	for (const auto &binding : bindings) {
		auto data = binding.module->loaded.data();
		for (size_t byte = 0; byte < binding.width; ++byte)
			data[binding.address + byte] = static_cast<uint8_t>(binding.value >> (byte * 8));
	}
	return bindings.size();
}

}
