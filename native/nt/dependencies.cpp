#include "apiset.h"
#include "loader.h"
#include "memory.h"
#include "paths.h"
#include "system_exports.h"
#include "text.h"
#include "actctx.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <set>
#include <stdexcept>
#include <string_view>

namespace raven {

std::optional<std::filesystem::path> graphics_component(std::string_view name, bool is_64)
{
	std::string_view file;
	if (name == "dwrite.dll")
		file = "raven-dwrite.dll";
	else if (name == "d2d1.dll")
		file = "raven-d2d1.dll";
	else if (name == "d3d11.dll")
		file = "raven-d3d11.dll";
	else if (name == "dxgi.dll")
		file = "raven-dxgi.dll";
	else if (name == "uianimation.dll")
		file = "raven-uianimation.dll";
	else
		return std::nullopt;
	const auto component = std::filesystem::read_symlink("/proc/self/exe").parent_path() / (is_64 ? "" : "x86") / file;
	if (std::filesystem::is_regular_file(component))
		return component;
	return std::nullopt;
}

std::string system_library_name(std::string path)
{
	const auto slash = path.find_last_of("/\\");
	if (slash == path.npos)
		return {};
	for (auto &character : path) {
		if (character == '/')
			character = '\\';
		else if (character >= 'A' && character <= 'Z')
			character = static_cast<char>(character + ('a' - 'A'));
	}
	const auto folder = std::string_view(path).substr(0, slash);
	return folder == "c:\\windows\\system32" || folder == "c:\\windows\\syswow64" ? path.substr(slash + 1) : std::string();
}

std::optional<std::filesystem::path> wrapped_graphics_component(const ModuleSet &modules, const NativePaths &paths, const std::string &name, bool is_64)
{
	const auto loaded = modules.all().find(name);
	if (loaded == modules.all().end() || !program_may_replace(name))
		return std::nullopt;
	const auto &file = loaded->second->file.empty() ? loaded->second->bytes.origin() : loaded->second->file;
	const auto component = graphics_component(name, is_64);
	if (file.empty() || !component || *component == file)
		return std::nullopt;
	// A library that the prefix has in the system directory comes before the runtime's, which is of no use without one to pass calls to.
	if (const auto system = paths.resolve(u"C:\\Windows\\System32\\" + from_utf8(name)); system && system->exists)
		return system->host == file ? std::nullopt : std::optional(system->host);
	return configured_d3d_library(name, is_64) ? component : std::nullopt;
}

void add_component_fallbacks(ModuleSet &modules)
{
	// Raven's d3d11.dll and dxgi.dll serve their creation functions and pass every other name to the library each is given.
	modules.add_export_fallback("d3d11.dll", "d3d11-backend.dll", "raven-d3d11.dll");
	modules.add_export_fallback("dxgi.dll", "dxgi-backend.dll", "raven-dxgi.dll");
	modules.add_export_fallback("system32-d3d11.dll", "d3d11-backend.dll", "raven-d3d11.dll");
	modules.add_export_fallback("system32-dxgi.dll", "dxgi-backend.dll", "raven-dxgi.dll");
}

std::optional<std::filesystem::path> configured_d3d_library(std::string_view name, bool is_64)
{
	static constexpr std::string_view libraries[]{"dxgi.dll", "d3d11.dll", "d3d10core.dll", "d3d10_1.dll",
		"d3d9.dll", "d3d8.dll", "d3d12.dll", "d3d12core.dll"};
	// Raven's d3d11.dll and dxgi.dll load the libraries they are given by other names.
	if (name == "d3d11-backend.dll")
		name = "d3d11.dll";
	else if (name == "dxgi-backend.dll")
		name = "dxgi.dll";
	else if (std::find(std::begin(libraries), std::end(libraries), name) == std::end(libraries))
		return std::nullopt;
	if (const char *directories = std::getenv("RAVEN_D3D_DIRECTORY"))
		for (std::string_view rest = directories; !rest.empty();) {
			const auto colon = rest.find(':');
			if (const auto part = rest.substr(0, colon); !part.empty()) {
				const auto candidate = std::filesystem::path(part) / name;
				if (std::filesystem::is_regular_file(candidate))
					return candidate;
			}
			rest = colon == rest.npos ? std::string_view() : rest.substr(colon + 1);
		}
	const auto runtime_directory = std::filesystem::read_symlink("/proc/self/exe").parent_path();
	const auto candidate = runtime_directory / (is_64 ? "" : "x86") / name;
	if (std::filesystem::is_regular_file(candidate))
		return candidate;
	// A private D3D 10.1 build can supply the bridge to the selected d3d10core.dll.
	if (name == "d3d10_1.dll") {
		const auto component = runtime_directory / (is_64 ? "" : "x86") / "raven-d3d10_1.dll";
		if (std::filesystem::is_regular_file(component))
			return component;
	}
	return std::nullopt;
}

void validate_native_image(const PEImage &image,std::string_view name,bool is_64)
{
	if (image.is_64!=is_64) throw std::runtime_error(is_64 ? "native PE32 execution is not implemented" : "native x86 process cannot mix PE64 modules: "+std::string(name));
	// Managed code is the runtime's to start; a runtime header that does not hold IMAGE_COR20_HEADER is no image Windows would load.
	const auto &runtime=image.directories[14];
	if ((runtime.address || runtime.size) && (!runtime.address || runtime.size<72))
		throw std::runtime_error("native image has a malformed runtime header: "+std::string(name));
	if (image.directories[13].address || image.directories[13].size)
		for (const auto &descriptor:image.delay_imports())
			if (!(image.file_span(descriptor.descriptor_address,4)[0] & 1))
				throw std::runtime_error("native legacy-VA delay helper execution is not implemented: "+std::string(name));
}

uint64_t program_start(const ModuleSet &modules, const PEModule &entry)
{
	if (entry.image.directories[14].address && entry.image.directories[14].size)
		return modules.resolve(PEImport{"mscoree.dll", "_CorExeMain", 0, false, 0});
	return entry.loaded.base() + entry.image.entry;
}

void load_initial_dependencies(ModuleSet &modules,
	const std::function<std::optional<ModuleBytes>(std::string_view)> &source,
	std::span<const std::string_view> native_modules,bool is_64,bool tolerate_missing)
{
	modules.set_answered_libraries(runtime_answers);
	if (!source) return;
	std::vector<PEModule *> pending,staged;
	for (const auto &[name,module]:modules.all()) pending.push_back(module.get());
	try {
		for (size_t index=0;index<pending.size();++index) {
			// A .NET image starts in the runtime's shim, which the loader brings in whether or not the image imports it, as Windows does
			// for programs whose native imports it leaves out.
			auto symbols=pending[index]->imports;
			if (pending[index]->image.directories[14].address && pending[index]->image.directories[14].size)
				symbols.push_back(PEImport{"mscoree.dll","_CorExeMain",0,false,0});
			// The libraries this module goes without: only the first of the functions it imports from one has to find that out.
			std::set<std::string_view> without;
			for (const auto &symbol:symbols) {
				if (without.contains(symbol.module)) continue;
				for (;;) {
					try { modules.require(symbol);break; }
					catch (const std::runtime_error &error) {
						const std::string_view message=error.what();
						if (!message.starts_with("missing PE module: ")) throw;
						const std::string identity(message.substr(19));
						if (std::find(native_modules.begin(),native_modules.end(),identity)!=native_modules.end()) break;
						// An API set name stands for the system library that implements it; that library is served natively, and alias_api_sets
						// ties the name to it once the runtime has made it.
						if (const auto host=apiset_host(identity); !host.empty() && host!="ucrtbase.dll") {
							const auto system_names=system_library_names();
							if (std::find(native_modules.begin(),native_modules.end(),host)!=native_modules.end() ||
								std::find(system_names.begin(),system_names.end(),host)!=system_names.end()) break;
						}
						// A C runtime contract resolves through the runtime component, whichever contract version the module names.
						if (apiset_host(identity)=="ucrtbase.dll") {
							if (!modules.all().contains("ucrtbase.dll")) {
								auto bytes=source("ucrtbase.dll");
								if (!bytes) throw;
								const PEImage image(*bytes);validate_native_image(image,"ucrtbase.dll",is_64);
								staged.reserve(staged.size()+1);pending.reserve(pending.size()+1);
								auto &module=modules.add("ucrtbase.dll",std::move(*bytes));
								staged.push_back(&module);pending.push_back(&module);
							}
							modules.add_alias(identity,"ucrtbase.dll");
							continue;
						}
						if (modules.all().size()>=10000) throw std::runtime_error("native DLL graph exceeds module limit");
						// A library's own manifest names the side-by-side assemblies its imports come from (a private one beside the program
						// among them): the loader looks there first, as Windows does.
						std::optional<ModuleBytes> bytes;
						std::filesystem::path redirected;
						if (const auto own=activation_contexts().module_manifest(pending[index]->image))
							if (const auto folder=activation_contexts().assembly_folder(*own,identity)) {
								std::error_code error;
								for (const auto &entry:std::filesystem::directory_iterator(*folder,error)) {
									auto file=entry.path().filename().string();
									for (auto &character:file) if (character>='A' && character<='Z') character=static_cast<char>(character+('a'-'A'));
									if (file==identity && entry.is_regular_file(error)) { bytes=ModuleBytes::map(entry.path()); redirected=entry.path(); break; }
								}
							}
						// An import that names its library by a path relative to the folders searched, as Core/Activation64.dll, is looked for at
						// that path; the module is known by its file name.
						auto requested=symbol.module;
						for (auto &character:requested) character=character=='\\' ? '/' : character>='A' && character<='Z' ? char(character+('a'-'A')) : character;
						if (requested.find('.')==requested.npos) requested+=".dll";
						const bool relative=requested.find('/')!=requested.npos;
						if (!bytes) bytes=source(relative ? requested : identity);
						if (!bytes) {
							const auto system_names=system_library_names();
							if (tolerate_missing || std::find(system_names.begin(),system_names.end(),identity)!=system_names.end()) break;
							throw;
						}
						const PEImage image(*bytes);validate_native_image(image,identity,is_64);
						if (!(image.characteristics & 0x2000)) throw std::runtime_error("native startup dependency must be a DLL: "+identity);
						staged.reserve(staged.size()+1);pending.reserve(pending.size()+1);
						if (relative && redirected.empty()) redirected=bytes->origin();
						auto &module=modules.add(identity,std::move(*bytes));
						if (!redirected.empty()) module.file=redirected;
						staged.push_back(&module);pending.push_back(&module);
					}
				}
				if (modules.lacks(symbol.module)) without.insert(symbol.module);
			}
		}
	} catch (...) {
		for (auto item=staged.rbegin();item!=staged.rend();++item) modules.remove(**item);
		throw;
	}
}

void alias_api_sets(ModuleSet &modules)
{
	std::vector<std::string> names;
	for (const auto &[name,module]:modules.all())
		for (const auto &symbol:module->imports) {
			auto identity=symbol.module;
			for (auto &character : identity) if (character>='A' && character<='Z') character=char(character+('a'-'A'));
			if (identity.find('.')==identity.npos) identity+=".dll";
			if (!modules.all().contains(identity)) names.push_back(identity);
		}
	for (const auto &identity:names) {
		auto host=apiset_host(identity);
		if (host.empty()) host=older_runtime_host(identity);
		if (!host.empty() && modules.all().contains(host) && !modules.all().contains(identity))
			modules.add_alias(identity,host);
	}
}

void forward_opengl_formats(ModuleSet &modules, PEModule &provider)
{
	if (provider.name != "gdi32.dll" || !provider.runtime_api)
		return;
	const auto backend = modules.all().find("opengl32.dll");
	if (backend == modules.all().end() || backend->second->runtime_api)
		return;
	for (const char *name : {"ChoosePixelFormat", "DescribePixelFormat", "GetPixelFormat", "SetPixelFormat", "SwapBuffers"}) {
		const std::string target = std::string("wgl") + name;
		const auto symbol = provider.export_names.find(name);
		if (symbol != provider.export_names.end() && backend->second->export_names.contains(target))
			provider.exports.at(symbol->second).forwarder = "opengl32." + target;
	}
}

void register_image(NativeMemory &memory, const PEModule &module)
{
	std::vector<std::pair<std::pair<uint64_t,uint64_t>,uint32_t>> sections;
	sections.push_back({{0,module.image.headers_size},2});
	for (const auto &section:module.image.sections) {
		const bool execute=section.characteristics & 0x20000000U, write=section.characteristics & 0x80000000U;
		sections.push_back({{section.address,std::max<uint32_t>(section.virtual_size,section.file_size)},execute ? (write ? 0x40U : 0x20U) : write ? 0x04U : 0x02U});
	}
	memory.add_image(module.loaded.base(),module.image.image_size,sections);
}

void register_images(NativeMemory &memory, const ModuleSet &modules)
{
	for (const auto &[name,module]:modules.all())
		register_image(memory,*module);
}

}
