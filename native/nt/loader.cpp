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

bool is_system_directory(const NativePaths &paths, const std::filesystem::path &folder)
{
	auto path = to_utf8(paths.dos(folder));
	for (auto &character : path)
		if (character >= 'A' && character <= 'Z')
			character = static_cast<char>(character + ('a' - 'A'));
	while (path.ends_with('\\'))
		path.pop_back();
	return path == "c:\\windows\\system32" || path == "c:\\windows\\syswow64";
}

ProgramLibraries::ProgramLibraries(std::u16string_view image_path, bool is_64) : is_64(is_64)
{
	const auto prefix = NativePrefix::from_environment();
	const NativePaths paths(prefix);
	if (const auto program = paths.resolve(image_path); program && program->exists && !is_system_directory(paths, program->host.parent_path()))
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
		for (const auto &[from, to] : modules.dependencies(*module))
			dependencies[from].push_back(to);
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
	const auto name = from_utf8(module.name);
	return &module == &entry ? image_path : module.runtime_api ? u"C:\\Windows\\System32\\" + name :
		!module.file.empty() ? paths.dos(module.file) : paths.library_location(image_path, name, entry.image.is_64);
}

}
