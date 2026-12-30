#include "x86_loader.h"
#include "actctx.h"
#include "loader.h"

#include "apiset.h"
#include "text.h"
#include "system_exports.h"

#include <algorithm>
#include <utility>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>

namespace raven {

namespace {

std::string lowered(std::string text)
{
	for (auto &character : text)
		if (character >= 'A' && character <= 'Z')
			character = static_cast<char>(character + ('a' - 'A'));
	return text;
}

std::vector<uint8_t> read_all(const std::filesystem::path &path)
{
	std::ifstream stream(path, std::ios::binary | std::ios::ate);
	const auto size = stream ? stream.tellg() : std::streampos(-1);
	if (size <= 0)
		return {};
	std::vector<uint8_t> bytes(static_cast<size_t>(size));
	stream.seekg(0);
	if (!stream.read(reinterpret_cast<char *>(bytes.data()), size))
		bytes.resize(static_cast<size_t>(stream.gcount()));
	return bytes;
}

bool trace()
{
	return getenv("RAVEN_TRACE_X86") != nullptr;
}

}

NativeX86Loader::NativeX86Loader(NativeProcess &process, NativeEnvironment &environment, ModuleSet &modules, const NativePaths &paths,
	std::function<NativeResult(uint64_t, std::span<const uint64_t>)> call)
	: process(process), environment(environment), modules(modules), paths(paths), call(std::move(call))
{
}

std::optional<std::vector<uint8_t>> NativeX86Loader::read_library(const std::string &name, std::string &identity, std::filesystem::path &file) const
{
	// The runtime's own components come from beside it, in their 32-bit builds.
	if (std::find(std::begin(runtime_components), std::end(runtime_components), name) != std::end(runtime_components)) {
		const auto component = std::filesystem::read_symlink("/proc/self/exe").parent_path() / "x86" / name;
		if (std::filesystem::exists(component)) {
			identity = name;
			return read_all(component);
		}
	}
	// The C runtime comes from the runtime's own directory, in its 32-bit build.
	if (name == "ucrtbase.dll") {
		const auto component = std::filesystem::read_symlink("/proc/self/exe").parent_path() / "ucrtbase32.dll";
		if (!std::filesystem::exists(component))
			return std::nullopt;
		identity = name;
		return read_all(component);
	}
	// A name alone that an assembly of the context in effect declares comes from that assembly's folder, as Windows redirects it.
	if (name.find_first_of("/\\:") == std::string::npos)
		if (const auto folder = activation_contexts().library_folder(name)) {
			std::error_code error;
			for (const auto &entry : std::filesystem::directory_iterator(*folder, error))
				if (lowered(entry.path().filename().string()) == name && entry.is_regular_file(error)) {
					identity = name;
					file = entry.path();
					return read_all(entry.path());
				}
		}
	auto resolved = paths.find_library(application_directory + u"\\program.exe", from_utf8(name), false, library_flags);
	// The files of the system directory that carry the names of the runtime's own libraries are there to be read, not loaded.
	if (resolved && resolved->exists)
		if (const auto names = system_library_names(); std::find(names.begin(), names.end(), lowered(resolved->host.filename().string())) != names.end())
			if (const auto place = lowered(to_utf8(paths.dos(resolved->host))); place.starts_with("c:\\windows\\sys"))
				resolved.reset();
	if (!resolved || !resolved->exists || resolved->other_width || !std::filesystem::is_regular_file(resolved->host)) {
		// The common controls, DirectSound, DirectInput and the DirectX libraries of one version resolve to the runtime's components when the
		// program does not ship its own, however late it loads them.
		if (std::find(std::begin(fallback_components), std::end(fallback_components), name) != std::end(fallback_components) ||
			std::find(std::begin(versioned_components), std::end(versioned_components), name) != std::end(versioned_components)) {
			const auto component = std::filesystem::read_symlink("/proc/self/exe").parent_path() / "x86" / name;
			if (std::filesystem::exists(component)) {
				identity = name;
				file = component;
				return read_all(component);
			}
		}
		// Direct2D, DirectWrite and Windows Animation are named by the system directory's path, as on Windows, whatever file serves them.
		if (const auto component = graphics_component(name, false)) {
			identity = name;
			return read_all(*component);
		}
		if (const auto configured = configured_d3d_library(name, false)) {
			identity = name;
			file = *configured;
			return read_all(file);
		}
		if (!resolved || !resolved->other_width)
			return std::nullopt;
	}
	identity = lowered(resolved->host.filename().string());
	file = resolved->host;
	return read_all(resolved->host);
}

// Brings one library into the process, with its dependencies; null when it is not available.
PEModule *NativeX86Loader::bring(const std::string &requested)
{
	auto name = lowered(requested);
	if (name.find('.') == std::string::npos)
		name += ".dll";
	if (const auto host = apiset_host(name); !host.empty()) {
		if (!modules.all().contains(host) && !bring(host))
			return nullptr;
		if (!modules.all().contains(name))
			modules.add_alias(name, host);
		name = host;
	}
	if (const auto found = modules.all().find(name); found != modules.all().end())
		return found->second.get();
	std::optional<std::filesystem::path> component;
	// A system library named by its path is the runtime's, as it is by its name; any library named by its path in the system directory is
	// looked for as by its name, so a program that loads comctl32.dll from System32 gets the one the runtime has.
	if (const auto slash = name.find_last_of("/\\:"); slash != std::string::npos) {
		const auto base = name.substr(slash + 1);
		if (const auto found = modules.all().find(base); found != modules.all().end() && found->second->runtime_api)
			return found->second.get();
		// One image per file: a library already loaded by its name, or as an import, is the one its full path names.
		if (const auto found = modules.all().find(base); found != modules.all().end())
			if (const auto here = path_key(name))
				if (found->second->file.empty() ? path_key(base) == here : lowered(found->second->file.string()) == *here)
					return found->second.get();
		if (!system_library_name(name).empty()) {
			if (const auto fallback = modules.all().find("system32-" + base); fallback != modules.all().end())
				return fallback->second.get();
			component = wrapped_graphics_component(modules, paths, base, false);
			if (!component)
				return bring(base);
			name = "system32-" + base;
		}
	}
	if ((library_flags & 0x1f00) == 0x800) {
		if (const auto fallback = modules.all().find("system32-" + name); fallback != modules.all().end())
			return fallback->second.get();
	}
	std::string identity;
	std::filesystem::path file;
	std::optional<std::vector<uint8_t>> bytes;
	if (component) {
		identity = name;
		file = *component;
		bytes = read_all(file);
	} else {
		bytes = read_library(name, identity, file);
	}
	if (!bytes) {
		if (const auto fallback = modules.all().find("system32-" + name); fallback != modules.all().end())
			return fallback->second.get();
		if (const auto host = older_runtime_host(name); !host.empty())
			if (auto *runtime = bring(std::string(host))) {
				modules.add_alias(name, std::string(host));
				return runtime;
			}
		if (trace())
			std::cerr << "raven: library file not found: " << requested << '\n';
		environment.set_last_error(126);
		return nullptr;
	}
	// A file that is no program image at all, a type library tried as a resource module first, is ERROR_BAD_EXE_FORMAT.
	std::optional<PEImage> parsed;
	try {
		parsed.emplace(*bytes);
	} catch (const std::runtime_error &) {
		environment.set_last_error(193);
		return nullptr;
	}
	const PEImage &image = *parsed;
	if (image.is_64 || (!(image.characteristics & 0x2000) && !(mapping_only && staged.empty()))) {
		environment.set_last_error(193);
		return nullptr;
	}
	if (modules.all().contains(identity))
		identity += "#" + std::to_string(modules.all().size());
	auto &added = modules.add(identity, std::move(*bytes), [&](uint64_t base, uint64_t size) { return process.memory_available(base, size); });
	added.file = file;
	staged.push_back(&added);
	if (mapping_only && staged.size() == 1) {
		added.imports.clear();
		return &added;
	}
	std::string missing;
	const auto record_missing = [&](const PEImport &symbol) {
		missing += " " + symbol.module + "!" + (symbol.by_ordinal ? "#" + std::to_string(symbol.ordinal) : symbol.name);
	};
	// A library's own manifest names the side-by-side assemblies its imports come from, the C runtime of its compiler most often.
	// Its context is the one in effect while it and the libraries it brings in start, which the C runtime checks it was found by.
	const auto own = activation_contexts().module_manifest(added.image);
	const uint64_t context = own ? activation_contexts().create({*own, {}}) : importer_context;
	if (context)
		entry_contexts[&added] = context;
	const auto outer = importer_context;
	importer_context = context;
	for (const auto &symbol : added.imports) {
		const auto dependency = lowered(symbol.module);
		if (own && !modules.all().contains(dependency))
			if (const auto folder = activation_contexts().assembly_folder(*own, dependency))
				bring(lowered(to_utf8(paths.dos(*folder))) + "\\" + dependency);
		if (!modules.all().contains(dependency) && !bring(dependency)) {
			record_missing(symbol);
			continue;
		}
		// An export forwarded to a library nothing has loaded yet brings that library in, as an import of its own would.
		std::set<std::string> brought;
		for (;;) {
			try {
				modules.require(symbol);
			} catch (const std::runtime_error &error) {
				const std::string_view message = error.what();
				if (message.starts_with("missing PE module: ")) {
					const std::string target(message.substr(19));
					if (brought.insert(target).second && bring(target))
						continue;
				}
				record_missing(symbol);
			}
			break;
		}
	}
	importer_context = outer;
	if (!missing.empty())
		throw std::runtime_error("unresolved imports in " + identity + ":" + missing);
	return &added;
}

std::optional<std::string> NativeX86Loader::path_key(const std::string &name) const
{
	std::optional<NativePaths::Resolved> resolved;
	if (name.find_first_of("/\\:") != std::string::npos)
		resolved = paths.resolve(std::u16string(name.begin(), name.end()));
	else if (!application_directory.empty())
		resolved = paths.find_library(application_directory + u"\\program.exe", from_utf8(name), false, library_flags);
	if (!resolved || !resolved->exists || !std::filesystem::is_regular_file(resolved->host))
		return std::nullopt;
	return lowered(resolved->host.string());
}

uint64_t NativeX86Loader::find(const std::string &name) const
{
	if (const auto system = system_library_name(name); program_may_replace(system))
		if (const auto beside = modules.all().find("system32-" + system); beside != modules.all().end())
			return beside->second->loaded.base();
	const auto key = path_key(name);
	const auto found = key ? held.find(*key) : held.end();
	return found == held.end() ? 0 : found->second.module->loaded.base();
}

// The loader lock: one thread loads or releases libraries at a time, and another that asks meanwhile waits until it is done, as on
// Windows; the thread that holds it may load again from an entry point.
struct NativeX86Loader::LoaderLock {
	NativeX86Loader &loader;
	explicit LoaderLock(NativeX86Loader &owner) : loader(owner)
	{
		const uint32_t thread = loader.current_thread ? loader.current_thread() : 0;
		if (loader.lock_depth && loader.lock_owner != thread && loader.wait_for)
			loader.wait_for([this] { return loader.lock_depth == 0; });
		loader.lock_owner = thread;
		++loader.lock_depth;
	}
	~LoaderLock()
	{
		if (!--loader.lock_depth)
			loader.lock_owner = 0;
	}
};

void NativeX86Loader::hold(const std::function<void()> &work)
{
	const LoaderLock locked(*this);
	work();
}

void NativeX86Loader::take_over()
{
	lock_owner = current_thread ? current_thread() : 0;
	lock_depth = 1;
}

bool NativeX86Loader::release(uint64_t handle)
{
	const LoaderLock locked(*this);
	const auto found = std::find_if(held.begin(), held.end(), [&](const auto &item) { return item.second.module->loaded.base() == handle; });
	if (found == held.end())
		return false;
	if (--found->second.references)
		return true;
	const auto module = found->second.module;
	const bool mapped_only = found->second.mapped_only;
	held.erase(found);
	if (!mapped_only) {
		drop_unreachable();
		return true;
	}
	// A file mapped as data leaves the process with its last handle, so that the next load reads the file as it is then. A library that
	// imports from it, bound to it by its name, keeps it.
	const auto imported = [&](const auto &item) {
		return item.second.get() != module && std::any_of(item.second->imports.begin(), item.second->imports.end(), [&](const auto &symbol) {
			const auto named = modules.all().find(lowered(symbol.module));
			return named != modules.all().end() && named->second.get() == module;
		});
	};
	if (std::none_of(modules.all().begin(), modules.all().end(), imported)) {
		if (started_hook)
			started_hook(*module, false);
		unmap(*module);
	}
	return true;
}

void NativeX86Loader::unmap(PEModule &module)
{
	if (tls)
		tls->remove(module);
	if (unmapped_hook)
		unmapped_hook(module);
	process.unmap_image(module.loaded.base());
	modules.remove(module);
}

// The libraries that nothing holds any more: not the program, not a library that stays, by its imports or their forwarders.
std::vector<PEModule *> NativeX86Loader::take_unreachable()
{
	std::set<const PEModule *> reachable;
	std::vector<const PEModule *> pending;
	const auto reach = [&](const PEModule *module) {
		if (reachable.insert(module).second)
			pending.push_back(module);
	};
	for (const auto &[name, module] : modules.all())
		if (!leaving.contains(module.get()) && std::find(visiting.begin(), visiting.end(), module.get()) == visiting.end())
			reach(module.get());
	for (const auto &[path, item] : held)
		reach(item.module);
	while (!pending.empty()) {
		const auto *module = pending.back();
		pending.pop_back();
		try {
			for (const auto &[from, dependency] : modules.dependencies(*module))
				reach(dependency);
			continue;
		} catch (const std::runtime_error &) {
		}
		for (const auto &symbol : module->imports) {
			// A library the program starts with can name what this runtime does not have; that leads nowhere.
			try {
				for (const auto *dependency : modules.resolution_path(symbol))
					reach(dependency);
			} catch (const std::runtime_error &) {
			}
		}
	}
	std::vector<PEModule *> gone;
	for (auto item = visiting.rbegin(); item != visiting.rend(); ++item)
		if (!reachable.contains(*item))
			gone.push_back(*item);
	std::erase_if(visiting, [&](const auto *item) { return !reachable.contains(item); });
	return gone;
}

void NativeX86Loader::drop_unreachable()
{
	const auto gone = take_unreachable();
	// A library can free another one as it is told: it is no longer among those that hold others then.
	leaving.insert(gone.begin(), gone.end());
	for (auto *module : gone) {
		if (started_hook)
			started_hook(*module, false);
		const uint64_t arguments[] = {module->loaded.base(), 0, 0};
		const auto tell = [&](uint64_t address) {
			if (const auto result = call(address, arguments); result.stop != NativeStop::returned)
				throw result;
		};
		if (tls)
			for (const auto callback : tls->callbacks(*module))
				tell(callback);
		if (module->image.entry)
			tell(module->loaded.base() + module->image.entry);
	}
	for (auto *module : gone) {
		leaving.erase(module);
		unmap(*module);
	}
}

// What a library that was found without its path is held by: its file, or its name for a component of the runtime.
static std::string holding_key(const PEModule &module)
{
	return lowered(module.file.empty() ? module.name : module.file.string());
}

// Another reference to a library already in the process. Those of the program itself and of the runtime stay in any case.
void NativeX86Loader::hold_again(PEModule &module)
{
	if (std::find(visiting.begin(), visiting.end(), &module) == visiting.end())
		return;
	for (auto &[path, item] : held)
		if (item.module == &module) {
			++item.references;
			return;
		}
	held[holding_key(module)] = {&module, 1};
}

void NativeX86Loader::reference(uint64_t base, bool pin)
{
	const auto found = std::find_if(visiting.begin(), visiting.end(), [&](const auto *item) { return item->loaded.base() == base; });
	if (found == visiting.end())
		return;
	if (pin)
		visiting.erase(found);
	else
		hold_again(**found);
}

uint64_t NativeX86Loader::load(std::string name, bool only_map, uint32_t search_flags)
{
	if (!call)
		return 0;
	const LoaderLock locked(*this);
	const auto previous_flags = library_flags;
	library_flags = search_flags;
	struct RestoreFlags { uint32_t &value; uint32_t previous; ~RestoreFlags() { value = previous; } } restore{library_flags, previous_flags};
	const auto key = path_key(name);
	if (key)
		if (const auto found = held.find(*key); found != held.end()) {
			++found->second.references;
			return found->second.module->loaded.base();
		}
	staged.clear();
	entry_contexts.clear();
	importer_context = 0;
	mapping_only = only_map;
	const auto existing = modules.all().size();
	bool mapped = false;
	// What this load brings is its own: an entry point that loads another library starts a list of its own.
	std::vector<PEModule *> loading;
	std::map<const PEModule *, uint64_t> starting;
	try {
		auto *root = bring(name);
		loading = std::exchange(staged, {});
		starting = std::exchange(entry_contexts, {});
		if (!root) {
			for (auto item = loading.rbegin(); item != loading.rend(); ++item)
				modules.remove(**item);
			return 0;
		}
		if (loading.empty()) {
			hold_again(*root);
			return root->loaded.base();
		}
		modules.bind_imports([&](const PEModule &module) { return std::find(loading.begin(), loading.end(), &module) != loading.end(); });
		for (auto item = loading.rbegin(); item != loading.rend(); ++item) {
			process.map_image((*item)->loaded);
			mapped = true;
			if (mapped_hook)
				mapped_hook(**item, *item == root ? nullptr : root, only_map && *item == root);
			if (tls)
				tls->add(**item);
		}
		// The new images start in dependency order, from the walk the 64-bit loader and a 32-bit program's first start use. The reversed
		// order the imports were followed in is not one: when the library imports A and then B, and B imports A too, A was found first
		// and B would start before it. Images loaded earlier have started already and are left out.
		std::vector<PEModule *> order;
		for (const auto *image : initialization_order(modules, *root))
			if (const auto found = std::find(loading.begin(), loading.end(), image); found != loading.end())
				order.push_back(*found);
		if (bound_hook)
			bound_hook(order);
		std::vector<PEModule *> attached;
		for (auto item = order.begin(); item != order.end(); ++item) {
			if (tls && !(only_map && *item == root))
				for (const auto callback : tls->callbacks(**item)) {
					const uint64_t arguments[] = {(*item)->loaded.base(), 1, 0};
					const auto result = call(callback, arguments);
					if (result.stop != NativeStop::returned)
						throw result;
				}
			if (only_map && *item == root)
				continue;
			if (!(*item)->image.entry) {
				if (started_hook)
					started_hook(**item, true);
				continue;
			}
			const uint64_t arguments[] = {(*item)->loaded.base(), 1, 0};
			auto &contexts = activation_contexts();
			const auto context = starting.find(*item);
			const uint32_t thread = contexts.current_thread ? contexts.current_thread() : 0;
			const auto cookie = context == starting.end() ? 0 : contexts.activate(thread, context->second);
			const auto result = call((*item)->loaded.base() + (*item)->image.entry, arguments);
			if (cookie)
				contexts.deactivate(thread, cookie);
			if (result.stop != NativeStop::returned)
				throw result;
			if (!uint32_t(result.value)) {
				// A library that refuses to start leaves the process with what it brought, as on Windows: the ones that started are told
				// they are detached, then every new image goes, so that the next load of that name starts it again.
				for (auto done = attached.rbegin(); done != attached.rend(); ++done) {
					if (started_hook)
						started_hook(**done, false);
					const uint64_t detach[] = {(*done)->loaded.base(), 0, 0};
					const auto detached = call((*done)->loaded.base() + (*done)->image.entry, detach);
					if (detached.stop != NativeStop::returned)
						throw detached;
				}
				for (auto gone = loading.rbegin(); gone != loading.rend(); ++gone) {
					if (tls)
						tls->remove(**gone);
					if (unmapped_hook)
						unmapped_hook(**gone);
					process.unmap_image((*gone)->loaded.base());
					modules.remove(**gone);
				}
				environment.set_last_error(1114);
				return 0;
			}
			attached.push_back(*item);
			if (started_hook)
				started_hook(**item, true);
		}
		if (!only_map)
			visiting.insert(visiting.end(), order.begin(), order.end());
		held[key ? *key : holding_key(*root)] = {root, 1, only_map};
		return root->loaded.base();
	} catch (const NativeResult &) {
		throw;
	} catch (const std::exception &failure) {
		if (loading.empty())
			loading = std::exchange(staged, {});
		if (trace())
			std::cerr << "raven: cannot load " << name << ": " << failure.what() << '\n';
		// An image that never reached the guest must not stay in the set, or a later load would find it by name, never mapped or bound.
		if (!mapped)
			for (auto item = loading.rbegin(); item != loading.rend(); ++item)
				modules.remove(**item);
		(void)existing;
		environment.set_last_error(126);
		return 0;
	}
}

}
