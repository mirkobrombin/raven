#include "loader.h"
#include "paths.h"
#include "providers.h"
#include "system_exports.h"
#include "text.h"

#include <algorithm>
#include <cstdlib>
#include <stdexcept>
#include <sys/mman.h>

namespace raven {

ProgramLibraries::ProgramLibraries(std::u16string_view image_path, bool is_64) : is_64(is_64)
{
	const auto prefix = NativePrefix::from_environment();
	const NativePaths paths(prefix);
	if (const auto program = paths.resolve(image_path); program && program->exists)
		folder = program->host.parent_path();
}

bool ProgramLibraries::contains(std::string_view dll)
{
	if (folder.empty() || !program_may_replace(dll))
		return false;
	if (const auto known = answers.find(dll); known != answers.end())
		return known->second;
	if (!files) {
		files.emplace();
		std::error_code error;
		for (std::filesystem::directory_iterator walk(folder, error), end; !error && walk != end; walk.increment(error)) {
			auto filename = walk->path().filename().string();
			for (auto &character : filename)
				if (character >= 'A' && character <= 'Z')
					character = static_cast<char>(character + ('a' - 'A'));
			files->emplace(std::move(filename), walk->path());
		}
	}
	bool present = false;
	if (const auto file = files->find(std::string(dll)); file != files->end()) {
		std::error_code error;
		if (std::filesystem::is_regular_file(file->second, error))
			if (const auto mapped = ModuleBytes::map(file->second)) {
				try {
					const PEImage image(*mapped);
					present = image.is_64 == is_64 && (image.characteristics & 0x2000);
				} catch (...) {}
			}
	}
	answers.emplace(std::string(dll), present);
	return present;
}

std::vector<const PEModule *> initialization_order(const ModuleSet &modules, const PEModule &entry)
{
	std::map<const PEModule *, std::vector<const PEModule *>> dependencies;
	bool found_entry = false;
	for (const auto &[name, module] : modules.all()) {
		found_entry |= module.get() == &entry;
		dependencies[module.get()];
		for (const auto &symbol : module->imports) {
			const auto path = modules.resolution_path(symbol);
			dependencies[module.get()].push_back(path.at(0));
			for (size_t index = 1; index < path.size(); ++index)
				dependencies[path[index - 1]].push_back(path[index]);
		}
	}
	if (!found_entry)
		throw std::runtime_error("native initialization entry is outside its module graph");
	std::map<const PEModule *, int> visited;
	std::vector<const PEModule *> result;
	const auto walk = [&](const PEModule *root) {
		if (visited[root])
			return;
		std::vector<std::pair<const PEModule *, size_t>> stack{{root, 0}};
		visited[root] = 1;
		while (!stack.empty()) {
			auto &[module, index] = stack.back();
			const auto &edges = dependencies.at(module);
			if (index == edges.size()) {
				visited[module] = 2;
				result.push_back(module);
				stack.pop_back();
				continue;
			}
			const auto next = edges[index++];
			if (!visited[next]) {
				visited[next] = 1;
				stack.emplace_back(next, 0);
			}
		}
	};
	walk(&entry);
	for (const auto &[name, module] : modules.all())
		walk(module.get());
	return result;
}

std::u16string module_location(const PEModule &module, const PEModule &entry, const std::u16string &image_path, const NativePaths &paths)
{

void NativeLoaderData::add(const PEModule &module)
{
	const auto found = modules.all().find(module.name);
	if (found == modules.all().end() || found->second.get() != &module || nodes.contains(&module) ||
		nodes.size() >= 10000 || !module.image.is_64 || (!(module.image.characteristics & 0x2000) && module.image.entry) ||
		module.name.size() > 32766 || std::any_of(module.name.begin(), module.name.end(), [](unsigned char c) { return c > 127; }))
		throw std::runtime_error("invalid dynamic native loader module");
	validate();
	if (process.read_memory(module.loaded.base(), 2) != std::vector<uint8_t>{0x4d, 0x5a})
		throw std::runtime_error("dynamic native loader module is not mapped");
	std::vector<uint8_t> bytes((0x120 + (module.name.size() + 1) * 2 + 4095) & ~size_t(4095));
	const auto address = process.map_memory(bytes.size(), PROT_READ | PROT_WRITE);
	try {
		const auto put = [&](size_t offset, uint64_t value, size_t width = 8) {
			for (size_t index = 0; index < width; ++index)
				bytes.at(offset + index) = static_cast<uint8_t>(value >> (index * 8));
		};
		put(0x30, module.loaded.base());
		put(0x38, module.image.entry ? module.loaded.base() + module.image.entry : 0);
		put(0x40, module.image.image_size, 4);
		for (const size_t offset : {size_t(0x48), size_t(0x58)}) {
			put(offset, module.name.size() * 2, 2);
			put(offset + 2, (module.name.size() + 1) * 2, 2);
			put(offset + 8, address + 0x120);
		}
		for (size_t index = 0; index < module.name.size(); ++index)
			put(0x120 + index * 2, static_cast<unsigned char>(module.name[index]), 2);
		process.write_memory(address, bytes);
		auto proposed = nodes;
		auto load = loaded;
		proposed.emplace(&module, Node{address, address});
		load.push_back(&module);
		publish(proposed, load, started);
		nodes.swap(proposed);
		loaded.swap(load);
	} catch (...) {
		process.unmap_memory(address);
		throw;
	}
}

void NativeLoaderData::initialized(const PEModule &module)
{
	if (!nodes.contains(&module) || !nodes.at(&module).allocation ||
		std::find(started.begin(), started.end(), &module) != started.end())
		throw std::runtime_error("invalid dynamic native loader initialization notification");
	auto init = started;
	init.push_back(&module);
	publish(nodes, loaded, init);
	started.swap(init);
}

void NativeLoaderData::remove(const PEModule &module)
{
	if (!nodes.contains(&module) || !nodes.at(&module).allocation)
		throw std::runtime_error("native loader release requires a dynamic entry");
	auto proposed = nodes;
	auto load = loaded;
	auto init = started;
	const auto allocation = proposed.at(&module).allocation;
	proposed.erase(&module);
	std::erase(load, &module);
	std::erase(init, &module);
	publish(proposed, load, init);
	process.unmap_memory(allocation);
	nodes.swap(proposed);
	loaded.swap(load);
	started.swap(init);
}

}
