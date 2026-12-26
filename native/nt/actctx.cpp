#include "actctx.h"
#include "text.h"
#include "pe/resources.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace raven {

namespace {

std::string lowered(std::string_view text)
{
	std::string result(text);
	for (auto &character : result)
		if (character >= 'A' && character <= 'Z')
			character = char(character + ('a' - 'A'));
	return result;
}

std::string trimmed(std::string_view text)
{
	constexpr std::string_view blanks = " \t\r\n";
	const auto first = text.find_first_not_of(blanks);
	return first == text.npos ? std::string() : std::string(text.substr(first, text.find_last_not_of(blanks) - first + 1));
}

// The manifest text as bytes of ASCII and UTF-8: UTF-16 manifests, with or without a byte order mark, are narrowed.
std::string manifest_text(std::string_view bytes)
{
	if (bytes.size() >= 3 && uint8_t(bytes[0]) == 0xef && uint8_t(bytes[1]) == 0xbb && uint8_t(bytes[2]) == 0xbf)
		return std::string(bytes.substr(3));
	const bool little = bytes.size() >= 2 && ((uint8_t(bytes[0]) == 0xff && uint8_t(bytes[1]) == 0xfe) || (bytes[0] == '<' && bytes[1] == 0));
	if (!little)
		return std::string(bytes);
	std::string narrow;
	for (size_t at = uint8_t(bytes[0]) == 0xff ? 2 : 0; at + 1 < bytes.size(); at += 2)
		narrow.push_back(bytes[at + 1] ? '?' : bytes[at]);
	return narrow;
}

// Versions compare component by component as numbers.
std::vector<uint32_t> version_parts(std::string_view version)
{
	std::vector<uint32_t> parts;
	uint32_t value = 0;
	for (const char character : version) {
		if (character == '.') {
			parts.push_back(value);
			value = 0;
		} else if (character >= '0' && character <= '9') {
			value = value * 10 + uint32_t(character - '0');
		}
	}
	parts.push_back(value);
	return parts;
}

// The window classes comctl32 6 declares, which every prefix keeps in its side-by-side store as Windows does.
constexpr const char *common_control_classes[] = {"Button", "ButtonListBox", "ComboBoxEx32", "ComboLBox", "Combobox", "Edit", "Listbox",
	"NativeFontCtl", "ReBarWindow32", "ScrollBar", "Static", "SysAnimate32", "SysDateTimePick32", "SysHeader32", "SysIPAddress32", "SysLink",
	"SysListView32", "SysMonthCal32", "SysPager", "SysTabControl32", "SysTreeView32", "ToolbarWindow32", "msctls_hotkey32", "msctls_progress32",
	"msctls_statusbar32", "msctls_trackbar32", "msctls_updown32", "tooltips_class32"};

std::string common_controls_manifest(std::string_view architecture, std::string_view version)
{
	std::string text = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
		"<assembly xmlns=\"urn:schemas-microsoft-com:asm.v1\" manifestVersion=\"1.0\">\n"
		"  <assemblyIdentity type=\"win32\" name=\"Microsoft.Windows.Common-Controls\" version=\"" + std::string(version) +
		"\" processorArchitecture=\"" + std::string(architecture) + "\" publicKeyToken=\"6595b64144ccf1df\"/>\n  <file name=\"comctl32.dll\">\n";
	for (const auto *name : common_control_classes)
		text += "    <windowClass>" + std::string(name) + "</windowClass>\n";
	return text + "  </file>\n</assembly>\n";
}

}

ActivationContexts &activation_contexts()
{
	static ActivationContexts contexts;
	return contexts;
}

void ActivationContexts::attach(KernelContext &context)
{
	kernel = &context;
	wide_process = context.entry.image.is_64;
	current_thread = [&context] { return context.threads.current_id(); };
	// The common controls' manifests: comctl32 creates its contexts from them and registers its version 6 classes inside.
	if (const auto store = context.paths.resolve(u"C:\\Windows\\WinSxS\\Manifests")) {
		manifests = store->host;
		std::error_code error;
		std::filesystem::create_directories(store->host, error);
		for (const auto *architecture : {"amd64", "x86"})
			for (const auto *version : {"6.0.2600.2982", "5.82.2600.2982"}) {
				const auto file = store->host / (std::string(architecture) + "_microsoft.windows.common-controls_6595b64144ccf1df_" + version +
					"_none_deadbeef.manifest");
				if (!std::filesystem::exists(file, error))
					std::ofstream(file) << common_controls_manifest(architecture, version);
			}
	}
	// The program's own manifest, resource 1 of type RT_MANIFEST, is the context in effect when no other is active.
	const auto &image = context.entry;
	const auto directory = image.image.directories[2];
	if (!directory.address || !directory.size || directory.size > image.image.image_size)
		return;
	try {
		const auto resources = read_resources(directory, context.process.read_memory(image.loaded.base() + directory.address, directory.size),
			image.image.image_size);
		for (const auto &resource : resources)
			if (resource.type == ResourceKey(uint32_t(24)) && resource.name == ResourceKey(uint32_t(1)) && resource.size < 1024 * 1024) {
				const auto bytes = context.process.read_memory(image.loaded.base() + resource.data_address, resource.size);
				if (auto parsed = parse(std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()), false))
					process_default = create(Context{std::move(*parsed), context.launch.image_path});
				break;
			}
	} catch (...) {
	}
}

void ActivationContexts::detach()
{
	kernel = nullptr;
	current_thread = nullptr;
	current_table = nullptr;
	contexts.clear();
	stacks.clear();
	process_default = 0;
}

std::optional<ActivationContexts::Assembly> ActivationContexts::parse(std::string_view bytes, bool) const
{
	const auto text = manifest_text(bytes);
	Assembly root;
	bool identified = false, in_dependency = false, in_file = false, assembly = false;
	struct Namespace {
		size_t depth;
		std::string attribute, value;
	};
	std::vector<Namespace> namespaces;
	size_t depth = 0;
	std::optional<size_t> file_depth, settings_depth;
	size_t at = 0;
	while ((at = text.find('<', at)) != text.npos) {
		if (text.compare(at, 4, "<!--") == 0) {
			at = text.find("-->", at);
			if (at == text.npos)
				break;
			continue;
		}
		const auto end = text.find('>', at);
		if (end == text.npos)
			break;
		std::string_view tag(text.data() + at + 1, end - at - 1);
		at = end + 1;
		if (tag.empty() || tag[0] == '?' || tag[0] == '!')
			continue;
		const bool closing = tag[0] == '/';
		if (closing)
			tag.remove_prefix(1);
		const bool self_closing = !tag.empty() && tag.back() == '/';
		size_t name_end = 0;
		while (name_end < tag.size() && tag[name_end] != ' ' && tag[name_end] != '\t' && tag[name_end] != '\r' && tag[name_end] != '\n' &&
			tag[name_end] != '/')
			++name_end;
		const auto qualified = lowered(tag.substr(0, name_end));
		const auto colon = qualified.find(':');
		const auto element = qualified.substr(colon == qualified.npos ? 0 : colon + 1);
		// Attributes are name="value" or name='value'.
		std::map<std::string, std::string> attributes;
		for (size_t scan = name_end; scan < tag.size();) {
			while (scan < tag.size() && (tag[scan] == ' ' || tag[scan] == '\t' || tag[scan] == '\r' || tag[scan] == '\n'))
				++scan;
			const auto equals = tag.find('=', scan);
			if (equals == tag.npos)
				break;
			auto key = lowered(tag.substr(scan, equals - scan));
			while (!key.empty() && key.back() == ' ')
				key.pop_back();
			size_t open = equals + 1;
			while (open < tag.size() && tag[open] == ' ')
				++open;
			if (open >= tag.size() || (tag[open] != '"' && tag[open] != '\''))
				break;
			const auto close = tag.find(tag[open], open + 1);
			if (close == tag.npos)
				break;
			attributes[key] = std::string(tag.substr(open + 1, close - open - 1));
			scan = close + 1;
		}
		if (!closing)
			for (const auto &[name, value] : attributes)
				if (name == "xmlns" || name.starts_with("xmlns:"))
					namespaces.push_back({depth, name, value});
		if (element == "activatableclass" && !closing && !in_dependency && file_depth && depth == *file_depth + 1) {
			const auto key = colon == qualified.npos ? "xmlns" : "xmlns:" + qualified.substr(0, colon);
			const auto ns = std::find_if(namespaces.rbegin(), namespaces.rend(), [&](const auto &entry) { return entry.attribute == key; });
			const auto found = attributes.find("name");
			if (ns != namespaces.rend() && ns->value == "urn:schemas-microsoft-com:winrt.v1" &&
				found != attributes.end() && !found->second.empty() && !root.files.empty())
				root.winrt_classes.try_emplace(found->second, root.files.back());
		}
		if (element == "windowssettings")
			settings_depth = closing || self_closing ? std::nullopt : std::optional(depth + 1);
		else if (settings_depth && !closing && !self_closing && depth == *settings_depth) {
			const auto key = colon == qualified.npos ? "xmlns" : "xmlns:" + qualified.substr(0, colon);
			const auto space = std::find_if(namespaces.rbegin(), namespaces.rend(), [&](const auto &entry) { return entry.attribute == key; });
			root.settings.push_back({space == namespaces.rend() ? std::string() : space->value, std::string(tag.substr(colon == qualified.npos ? 0 : colon + 1, element.size())),
				text.substr(at, text.find('<', at) - at)});
		}
		if (closing && depth)
			--depth;
		if (closing || self_closing) {
			while (!namespaces.empty() && namespaces.back().depth >= depth)
				namespaces.pop_back();
		} else {
			++depth;
		}
		if (element == "assembly" && !closing)
			assembly = true;
		if (element == "dependentassembly")
			in_dependency = !closing && !self_closing;
		else if (element == "file") {
			in_file = !closing && !self_closing;
			file_depth = in_file && attributes.contains("name") ? std::optional(depth - 1) : std::nullopt;
			if (!closing && attributes.contains("name"))
				root.files.push_back(attributes["name"]);
		} else if (element == "assemblyidentity" && !closing) {
			Assembly identity{attributes["name"], attributes["version"], lowered(attributes["processorarchitecture"]), lowered(attributes["publickeytoken"]),
				{}, {}, {}, {}, {}};
			if (in_dependency) {
				if (auto resolved = resolve(identity))
					root.dependencies.push_back(std::move(*resolved));
			} else if (!identified) {
				identified = true;
				root.name = identity.name;
				root.version = identity.version;
				root.architecture = identity.architecture;
				root.token = identity.token;
				root.type = lowered(attributes["type"]);
			}
		} else if ((element == "comclass" || element == "clrclass" || element == "clrsurrogate") && !closing && !in_dependency &&
			attributes.contains("clsid")) {
			Assembly::ComClass entry;
			entry.kind = element == "comclass" ? Assembly::ComClass::native : element == "clrclass" ? Assembly::ComClass::managed
				: Assembly::ComClass::surrogate;
			if (entry.kind == Assembly::ComClass::native && (!in_file || root.files.empty()))
				continue;
			if (entry.kind == Assembly::ComClass::native)
				entry.file = root.files.back();
			entry.name = attributes["name"];
			entry.progid = attributes["progid"];
			entry.threading = attributes["threadingmodel"];
			entry.runtime = attributes["runtimeversion"];
			auto clsid = lowered(attributes["clsid"]);
			if (!clsid.starts_with('{'))
				clsid = "{" + clsid + "}";
			root.com_classes.emplace(std::move(clsid), std::move(entry));
		} else if (element == "supportedos" && !closing && attributes.contains("id")) {
			root.supported_os.push_back(lowered(attributes["id"]));
		} else if (element == "windowclass" && !closing && !self_closing && in_file && !in_dependency) {
			const auto close = text.find('<', at);
			if (close == text.npos)
				break;
			const std::string name = trimmed(std::string_view(text).substr(at, close - at));
			if (!name.empty())
				root.classes[lowered(name)] = lowered(attributes["versioned"]) != "no";
		}
	}
	// A program's manifest may leave out its own identity and still say which versions of Windows it supports.
	if (!assembly || (!identified && root.dependencies.empty() && root.supported_os.empty() && root.classes.empty() && root.com_classes.empty() &&
			root.settings.empty()))
		return std::nullopt;
	return root;
}

// An assembly a manifest depends on: the manifest in the side-by-side store with its name, key and architecture, at the highest version
// that keeps the major version asked for, as the publisher policies of the system assemblies redirect.
std::optional<ActivationContexts::Assembly> ActivationContexts::resolve(const Assembly &identity) const
{
	std::error_code error;
	// A private assembly lives with the program, as Windows looks for it: <name>.manifest in the program's folder, then
	// <name>\<name>.manifest; its files are beside its manifest. One without a public key token is looked for there first, one with a
	// key after the side-by-side store, so a strong-named assembly a program carries along is found too.
	const auto private_assembly = [&]() -> std::optional<Assembly> {
		if (identity.name.empty() || application.empty())
			return std::nullopt;
		for (const auto &place : {application / (identity.name + ".manifest"), application / identity.name / (identity.name + ".manifest")}) {
			if (!std::filesystem::is_regular_file(place, error))
				continue;
			std::ifstream input(place, std::ios::binary);
			const std::string bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
			auto candidate = parse(bytes, false);
			if (!candidate || lowered(candidate->name) != lowered(identity.name) || (!identity.token.empty() && candidate->token != identity.token))
				continue;
			candidate->folder = place.parent_path().string();
			return candidate;
		}
		return std::nullopt;
	};
	if (identity.token.empty())
		if (auto found = private_assembly())
			return found;
	if (manifests.empty() || identity.name.empty() || !std::filesystem::is_directory(manifests, error))
		return identity.token.empty() ? std::nullopt : private_assembly();
	const std::string architecture = identity.architecture.empty() || identity.architecture == "*" ? (wide_process ? "amd64" : "x86") : identity.architecture;
	const auto wanted = version_parts(identity.version);
	std::optional<Assembly> best;
	for (const auto &entry : std::filesystem::directory_iterator(manifests, error)) {
		const auto file = lowered(entry.path().filename().string());
		if (!file.ends_with(".manifest") || !file.starts_with(architecture + "_" + lowered(identity.name) + "_"))
			continue;
		std::ifstream input(entry.path(), std::ios::binary);
		const std::string bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
		auto candidate = parse(bytes, false);
		if (!candidate || lowered(candidate->name) != lowered(identity.name) || (!identity.token.empty() && candidate->token != identity.token))
			continue;
		const auto version = version_parts(candidate->version);
		if (!wanted.empty() && wanted[0] && version[0] != wanted[0])
			continue;
		if (!best || version > version_parts(best->version)) {
			candidate->folder = entry.path().stem().string();
			best = std::move(candidate);
		}
	}
	if (!best && !identity.token.empty())
		return private_assembly();
	return best;
}

// Whether a program's manifest sets activeCodePage to UTF-8, which makes that the code page of its ANSI functions.
static bool asks_for_unicode(std::string_view manifest)
{
	const auto text = lowered(std::string(manifest));
	auto at = text.find("<activecodepage");
	at = at == text.npos ? at : text.find('>', at);
	if (at == text.npos)
		return false;
	at = text.find_first_not_of(" \t\r\n", at + 1);
	return at != text.npos && text.compare(at, 5, "utf-8") == 0;
}

void ActivationContexts::prepare(const std::filesystem::path &store, bool wide, std::string_view program_manifest,
	const std::filesystem::path &application_folder)
{
	manifests = store;
	wide_process = wide;
	application = application_folder;
	program = program_manifest.empty() ? std::nullopt : parse(program_manifest, false);
	if (asks_for_unicode(program_manifest))
		use_unicode_ansi_page();
}

std::filesystem::path ActivationContexts::folder_of(const Assembly &assembly) const
{
	const std::filesystem::path folder(assembly.folder);
	return folder.is_absolute() ? folder : manifests.parent_path() / folder;
}

const ActivationContexts::Assembly *ActivationContexts::declaring(const Assembly &root, std::string_view name, uint32_t &index) const
{
	const auto wanted = lowered(name);
	for (const auto &dependency : root.dependencies) {
		++index;
		if (!dependency.folder.empty())
			for (const auto &file : dependency.files)
				if (lowered(file) == wanted)
					return &dependency;
		if (const auto *found = declaring(dependency, name, index))
			return found;
	}
	return nullptr;
}

std::optional<std::filesystem::path> ActivationContexts::library_folder(std::string_view name) const
{
	const Assembly *root = program ? &*program : nullptr;
	if (kernel && current_thread) {
		const auto context = contexts.find(current(current_thread()));
		root = context == contexts.end() ? nullptr : &context->second.root;
	}
	uint32_t index = 1;
	if (const auto *assembly = root ? declaring(*root, name, index) : nullptr)
		return folder_of(*assembly);
	return std::nullopt;
}

std::optional<ActivationContexts::Assembly> ActivationContexts::module_manifest(const PEImage &image) const
{
	const auto directory = image.directories[2];
	if (!directory.address || !directory.size || directory.size > image.image_size)
		return std::nullopt;
	try {
		for (const auto &resource : read_resources(directory, image.file_span(directory.address, directory.size), image.image_size))
			if (resource.type == ResourceKey(uint32_t(24)) && resource.name == ResourceKey(uint32_t(2)) && resource.size < 1024 * 1024) {
				const auto bytes = image.file_span(resource.data_address, resource.size);
				return parse(std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()), false);
			}
	} catch (const std::runtime_error &) {
	}
	return std::nullopt;
}

std::optional<std::filesystem::path> ActivationContexts::assembly_folder(const Assembly &root, std::string_view name) const
{
	uint32_t index = 1;
	if (const auto *assembly = declaring(root, name, index))
		return folder_of(*assembly);
	return std::nullopt;
}

std::optional<ActivationContexts::ServedClass> ActivationContexts::served_class(uint64_t handle, std::string_view clsid) const
{
	const auto context = contexts.find(handle);
	if (context == contexts.end())
		return std::nullopt;
	const auto key = lowered(clsid);
	// The textual identity of an assembly, as the documentation of SxsLookupClrGuid shows it: the name, then its attributes.
	const auto identity = [](const Assembly &assembly) {
		std::string text = assembly.name;
		const auto attribute = [&](const char *name, const std::string &value) {
			if (!value.empty())
				text += std::string(",") + name + "='" + value + "'";
		};
		attribute("version", assembly.version);
		attribute("publicKeyToken", assembly.token);
		attribute("processorArchitecture", assembly.architecture);
		attribute("type", assembly.type);
		return from_utf8(text);
	};
	uint32_t index = 0;
	std::optional<ServedClass> served;
	const std::function<void(const Assembly &, const std::u16string &)> search = [&](const Assembly &assembly, const std::u16string &folder) {
		++index;
		if (served)
			return;
		if (const auto found = assembly.com_classes.find(key); found != assembly.com_classes.end()) {
			served = ServedClass{found->second, {}, identity(assembly), index};
			served->module = found->second.kind == Assembly::ComClass::native ? folder + u"\\" + from_utf8(found->second.file) : u"mscoree.dll";
			return;
		}
		for (const auto &dependency : assembly.dependencies) {
			std::u16string place;
			if (kernel && !dependency.folder.empty())
				place = kernel->paths.dos(folder_of(dependency));
			search(dependency, place);
			if (served)
				return;
		}
	};
	const auto &source = context->second.source;
	const auto slash = source.find_last_of(u"\\/");
	std::u16string own = slash == source.npos ? std::u16string() : source.substr(0, slash);
	if (own.empty() && kernel)
		own = kernel->paths.dos(application);
	search(context->second.root, own);
	return served;
}

std::optional<uint32_t> ActivationContexts::library_roster(uint64_t handle, std::string_view name) const
{
	const auto context = contexts.find(handle);
	uint32_t index = 1;
	if (context != contexts.end() && declaring(context->second.root, name, index))
		return index;
	return std::nullopt;
}

std::optional<std::u16string> ActivationContexts::winrt_library(uint64_t handle, std::string_view name) const
{
	const auto found = contexts.find(handle);
	if (!kernel || found == contexts.end())
		return std::nullopt;
	const auto search = [&](const auto &self, const Assembly &assembly, const std::u16string &folder) -> std::optional<std::u16string> {
		if (const auto entry = assembly.winrt_classes.find(name); entry != assembly.winrt_classes.end()) {
			const auto &file = entry->second;
			if (file.empty() || file.find_first_of(":\\/") != file.npos || file == "." || file == "..")
				return std::u16string();
			return folder + u"\\" + from_utf8(file);
		}
		for (const auto &dependency : assembly.dependencies)
			if (auto path = self(self, dependency, kernel->paths.dos(folder_of(dependency))))
				return path;
		return std::nullopt;
	};
	const auto &source = found->second.source;
	const auto slash = source.find_last_of(u"\\/");
	const auto folder = slash == source.npos ? kernel->paths.dos(application) : source.substr(0, slash);
	return search(search, found->second.root, folder);
}

void ActivationContexts::set_compatibility_layer(std::u16string_view layers)
{
	// The layers are names separated by spaces, after an optional "~" or "!"; the first that names a version of Windows decides.
	static const std::pair<std::string_view, Version> versions[] = {{"WIN2000", {5, 0, 2195}}, {"WINXP", {5, 1, 2600}},
		{"WINXPSP1", {5, 1, 2600, 1}}, {"WINXPSP2", {5, 1, 2600, 2}}, {"WINXPSP3", {5, 1, 2600, 3}}, {"WINSRV03SP1", {5, 2, 3790, 1}},
		{"WINSRV03SP2", {5, 2, 3790, 2}}, {"VISTARTM", {6, 0, 6000}}, {"VISTASP1", {6, 0, 6001, 1}}, {"VISTASP2", {6, 0, 6002, 2}},
		{"WIN7RTM", {6, 1, 7600}}, {"WIN7SP1", {6, 1, 7601, 1}}, {"WIN8RTM", {6, 2, 9200}}, {"WIN81RTM", {6, 3, 9600}}};
	std::string name;
	const auto decide = [&] {
		for (const auto &[layer, version] : versions)
			if (name == layer && !layer_version)
				layer_version = version;
		name.clear();
	};
	for (const auto character : layers) {
		if (character == u' ' || character == u'\t') {
			decide();
			continue;
		}
		if ((character == u'~' || character == u'!') && name.empty())
			continue;
		name.push_back(character >= u'a' && character <= u'z' ? char(character - 32) : char(character < 128 ? character : '?'));
	}
	decide();
}

ActivationContexts::Version ActivationContexts::reported_version() const
{
	if (layer_version)
		return *layer_version;
	const auto context = contexts.find(process_default);
	if (context != contexts.end()) {
		const auto &supported = context->second.root.supported_os;
		const auto names = [&](std::string_view id) { return std::find(supported.begin(), supported.end(), id) != supported.end(); };
		if (names("{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}"))
			return {10, 0, 19045};
		if (names("{1f676c76-80e1-4239-95bb-83d0f6d0da78}"))
			return {6, 3, 9600};
	}
	return {6, 2, 9200};
}

uint64_t ActivationContexts::create(Context context)
{
	const auto handle = next_handle++;
	contexts.emplace(handle, std::move(context));
	return handle;
}

ActivationContexts::Context *ActivationContexts::find(uint64_t handle)
{
	const auto found = contexts.find(handle);
	return found == contexts.end() ? nullptr : &found->second;
}

void ActivationContexts::release(uint64_t handle)
{
	if (auto *context = find(handle); context && handle != process_default && !--context->references)
		contexts.erase(handle);
}

uint64_t ActivationContexts::current(uint32_t thread) const
{
	if (const auto found = stacks.find(thread); found != stacks.end() && !found->second.empty())
		return found->second.back().handle;
	return process_default;
}

uint64_t ActivationContexts::activate(uint32_t thread, uint64_t handle, uint64_t caller_frame)
{
	const auto cookie = next_cookie++;
	stacks[thread].push_back({handle, cookie, caller_frame});
	if (caller_frame)
		if (auto *active = find(handle))
			++active->references;
	publish(thread);
	return cookie;
}

void ActivationContexts::set_process_default(uint64_t handle)
{
	process_default = handle;
	if (current_table)
		for (size_t slot = 0; slot < current_slots; ++slot)
			__atomic_store_n(reinterpret_cast<uint32_t *>(current_table + slot * current_slot), uint32_t(0), __ATOMIC_RELEASE);
}

void ActivationContexts::set_current_table(uint8_t *table)
{
	current_table = table;
	for (const auto &[thread, stack] : stacks)
		publish(thread);
}

// The slot's thread is cleared first and written last, and the prelude reads it before and after the context, so a guest thread never
// takes the context another thread's slot is being given.
void ActivationContexts::publish(uint32_t thread)
{
	if (!current_table)
		return;
	auto *slot = current_table + (thread / 4 % current_slots) * current_slot;
	__atomic_store_n(reinterpret_cast<uint32_t *>(slot), uint32_t(0), __ATOMIC_RELEASE);
	__atomic_store_n(reinterpret_cast<uint64_t *>(slot + 8), current(thread), __ATOMIC_RELEASE);
	__atomic_store_n(reinterpret_cast<uint32_t *>(slot), thread, __ATOMIC_RELEASE);
}

bool ActivationContexts::deactivate(uint32_t thread, uint64_t cookie)
{
	auto &stack = stacks[thread];
	const auto found = std::find_if(stack.begin(), stack.end(), [&](const auto &frame) { return frame.cookie == cookie; });
	if (found == stack.end())
		return false;
	for (auto frame = found; frame != stack.end(); ++frame)
		if (frame->caller_frame)
			release(frame->handle);
	stack.erase(found, stack.end());
	publish(thread);
	return true;
}

uint64_t ActivationContexts::current_caller_frame(uint32_t thread) const
{
	const auto found = stacks.find(thread);
	return found == stacks.end() || found->second.empty() ? 0 : found->second.back().caller_frame;
}

void ActivationContexts::deactivate_caller_frame(uint32_t thread, uint64_t caller_frame)
{
	const auto found = stacks.find(thread);
	if (found == stacks.end() || found->second.empty() || found->second.back().caller_frame != caller_frame)
		return;
	deactivate(thread, found->second.back().cookie);
}

void ActivationContexts::clear_thread(uint32_t thread)
{
	if (const auto found = stacks.find(thread); found != stacks.end()) {
		for (const auto &frame : found->second)
			if (frame.caller_frame)
				release(frame.handle);
		stacks.erase(found);
		publish(thread);
	}
}

std::optional<std::string> ActivationContexts::registered_name(uint32_t thread, std::string_view name) const
{
	const auto found = stacks.find(thread);
	if (found == stacks.end() || found->second.empty())
		return std::nullopt;
	const auto context = contexts.find(found->second.back().handle);
	if (context == contexts.end())
		return std::nullopt;
	const auto &root = context->second.root;
	// Only version 6 and later carry their version in class names; the classes of earlier assemblies keep their plain names.
	const auto declared = root.classes.find(lowered(name));
	if (declared == root.classes.end() || !declared->second || version_parts(root.version)[0] < 6)
		return std::nullopt;
	return root.version + "!" + std::string(name);
}

std::optional<std::string> ActivationContexts::lookup_name(uint32_t thread, std::string_view name) const
{
	const auto context = contexts.find(current(thread));
	if (context == contexts.end())
		return std::nullopt;
	const auto key = lowered(name);
	const auto in = [&](const Assembly &assembly) -> std::optional<std::string> {
		const auto declared = assembly.classes.find(key);
		if (declared == assembly.classes.end() || !declared->second || version_parts(assembly.version)[0] < 6)
			return std::nullopt;
		return assembly.version + "!" + std::string(name);
	};
	if (auto own = in(context->second.root))
		return own;
	for (const auto &dependency : context->second.root.dependencies)
		if (auto found = in(dependency))
			return found;
	return std::nullopt;
}

void register_actctx_api(ApiRegistry &registry, KernelContext &context)
{
	auto &contexts = activation_contexts();
	contexts.attach(context);
	context.threads.add_end_listener([&contexts](uint32_t thread) { contexts.clear_thread(thread); });
	const auto thread = [&context] { return context.threads.current_id(); };
	registry.add("RavenWinRTClassLibrary", 3, [&contexts, thread](ApiCall &call) {
		if (!call[0])
			return;
		const auto path = contexts.winrt_library(contexts.current(thread()), to_utf8(call.wide(call[0], 512)));
		if (!path)
			return;
		if (path->empty()) {
			call.ret(UINT32_MAX);
			return;
		}
		if (call[1])
			call.put_wide(call[1], *path, call.u32(2));
		call.ret(path->size() + 1);
	});
	// CreateActCtxW(ACTCTXW): a manifest file, or a manifest resource of a module named by path or handle. CreateActCtxA takes the same
	// structure with its source path in the ANSI code page.
	const auto create = [&context, &contexts](ApiCall &call, bool ansi) {
		const bool narrow = call.pointer_width() == 4;
		const size_t size = narrow ? 32 : 56;
		if (!call[0]) {
			call.fail(87, UINT64_MAX);
			return;
		}
		const auto bytes = call.read(call[0], size);
		const auto word = [&](size_t at, size_t width) {
			uint64_t value = 0;
			std::memcpy(&value, bytes.data() + at, width);
			return value;
		};
		const uint32_t flags = uint32_t(word(4, 4));
		const uint64_t source = word(narrow ? 8 : 8, narrow ? 4 : 8);
		const uint64_t resource_name = word(narrow ? 20 : 32, narrow ? 4 : 8);
		const uint64_t module = word(narrow ? 28 : 48, narrow ? 4 : 8);
		std::string manifest;
		std::u16string path = !source ? std::u16string() : ansi ? from_ansi(call.narrow(source, 1024), system_ansi_page()) : call.wide(source, 1024);
		const bool from_resource = (flags & 0x8) || (flags & 0x80);
		if (from_resource) {
			// The resource of a loaded module, read from its image; RT_MANIFEST with the name asked for, else the first one.
			const PEModule *image = nullptr;
			if (flags & 0x80) {
				if (module == context.entry.loaded.base())
					image = &context.entry;
				for (const auto &[name, loaded] : context.modules.all())
					if (!image && loaded->loaded.base() == module)
						image = loaded.get();
			} else {
				const auto file = path.substr(path.find_last_of(u"\\/") == path.npos ? 0 : path.find_last_of(u"\\/") + 1);
				std::string key;
				for (const auto character : file)
					key.push_back(char(character < 128 ? std::tolower(int(character)) : '?'));
				if (const auto found = context.modules.all().find(key); found != context.modules.all().end())
					image = found->second.get();
				else if (context.launch.image_path == path)
					image = &context.entry;
			}
			if (image && image->image.directories[2].address) {
				const auto directory = image->image.directories[2];
				const auto resources = read_resources(directory, call.read(image->loaded.base() + directory.address, directory.size), image->image.image_size);
				for (const auto &resource : resources) {
					if (resource.type != ResourceKey(uint32_t(24)))
						continue;
					if ((flags & 0x8) && resource_name <= 0xffff && resource.name != ResourceKey(uint32_t(resource_name)))
						continue;
					const auto data = call.read(image->loaded.base() + resource.data_address, resource.size);
					manifest.assign(reinterpret_cast<const char *>(data.data()), data.size());
					break;
				}
			}
		} else if (const auto resolved = context.paths.resolve(path); resolved && resolved->exists) {
			std::ifstream input(resolved->host, std::ios::binary);
			manifest.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
		} else {
			call.fail(2, UINT64_MAX);
			return;
		}
		auto parsed = manifest.empty() ? std::nullopt : contexts.parse(manifest, false);
		if (!parsed) {
			call.fail(14001, UINT64_MAX);
			return;
		}
		const auto handle = contexts.create({std::move(*parsed), path});
		if (flags & 0x10)
			contexts.set_process_default(handle);
		call.ret(handle);
	};
	registry.add("CreateActCtxW", 1, [create](ApiCall &call) { create(call, false); });
	registry.add("CreateActCtxA", 1, [create](ApiCall &call) { create(call, true); });
	registry.add("AddRefActCtx", 1, [&contexts](ApiCall &call) {
		if (auto *found = contexts.find(call[0]))
			++found->references;
	});
	const auto release = [&contexts](ApiCall &call) { contexts.release(call[0]); };
	registry.add("ReleaseActCtx", 1, release);
	registry.add("RtlReleaseActivationContext", 1, release);
	registry.add("ZombifyActCtx", 1, [](ApiCall &call) { call.ret(1); });
	registry.add("ActivateActCtx", 2, [&contexts, thread](ApiCall &call) {
		if (call[0] && call[0] != UINT64_MAX && !contexts.find(call[0])) {
			call.fail(6);
			return;
		}
		const auto cookie = contexts.activate(thread(), call[0] == UINT64_MAX ? 0 : call[0]);
		if (call[1])
			call.store_pointer(call[1], cookie);
		call.ret(1);
	});
	registry.add("DeactivateActCtx", 2, [&contexts, thread](ApiCall &call) {
		if (call[1] >> 48 != ActivationContexts::current_cookie && !contexts.deactivate(thread(), call[1]) && call[1]) {
			call.fail(87);
			return;
		}
		call.ret(1);
	});
	const bool x86 = context.process.mode() == NativeMode::x86;
	// On x86 these exports take their two words in ECX and EDX and pop no stack arguments.
	registry.add("RtlActivateActivationContextUnsafeFast", x86 ? 0 : 2, [&contexts, thread, x86](ApiCall &call) {
		uint64_t frame, handle;
		if (x86) {
			const auto registers = call.process.general_registers();
			frame = uint32_t(registers.rcx);
			handle = uint32_t(registers.rdx);
		} else {
			frame = call[0];
			handle = call[1];
		}
		const auto width = call.pointer_width();
		const auto record = frame + 2 * width;
		call.store_pointer(record, contexts.current_caller_frame(thread()));
		call.store_pointer(record + width, handle);
		call.store<uint32_t>(record + 2 * width, 0);
		contexts.activate(thread(), handle, record);
	});
	registry.add("RtlDeactivateActivationContextUnsafeFast", x86 ? 0 : 1, [&contexts, thread, x86](ApiCall &call) {
		const auto frame = x86 ? uint64_t(uint32_t(call.process.general_registers().rcx)) : call[0];
		contexts.deactivate_caller_frame(thread(), frame + 2 * call.pointer_width());
	});
	registry.add("GetCurrentActCtx", 1, [&contexts, thread](ApiCall &call) {
		if (!call[0]) {
			call.fail(87);
			return;
		}
		const auto handle = contexts.current(thread());
		if (auto *found = contexts.find(handle))
			++found->references;
		call.store_pointer(call[0], handle);
		call.ret(1);
	});
	const auto write_basic_context = [](ApiCall &call, uint64_t handle, uint64_t buffer, uint64_t capacity, uint64_t length) {
		const size_t width = call.pointer_width(), needed = width * 2;
		if (length)
			call.store_pointer(length, needed);
		if (!buffer || capacity < needed)
			return false;
		call.store_pointer(buffer, handle);
		call.store_pointer(buffer + width, 0);
		return true;
	};
	// QueryActCtxW answers the basic information: the context and its flags. The detailed forms report that there is nothing to describe.
	registry.add("QueryActCtxW", 7, [&contexts, thread, write_basic_context](ApiCall &call) {
		const uint32_t flags = call.u32(0), information = call.u32(3);
		uint64_t handle = call[1];
		if (flags & 4)
			handle = contexts.current(thread());
		// A module handle or an address in one asks for the context of that module; modules share the process's here.
		else if (flags & 0x18)
			handle = contexts.process_default_context();
		if (information != 1) {
			call.fail(87);
			return;
		}
		if (!write_basic_context(call, handle, call[4], call[5], call[6])) {
			call.fail(122);
			return;
		}
		call.ret(1);
	});
	// QueryActCtxSettings(flags, context, schema, name, text, letters, needed): what the manifest's windowsSettings say, as it says it.
	registry.add("QueryActCtxSettingsW", 7, [&contexts, thread](ApiCall &call) {
		constexpr uint32_t error_invalid_parameter = 87, error_insufficient_buffer = 122, error_key_not_found = 14007;
		static constexpr std::string_view schemas = "http://schemas.microsoft.com/smi/", usual = "http://schemas.microsoft.com/smi/2005/windowssettings";
		const auto space = call[2] ? lowered(to_utf8(call.wide(call[2]))) : std::string(usual);
		if (call[6])
			call.store_pointer(call[6], 0);
		if (call.u32(0) || !call[3] || (call.u32(5) && !call[4]) || !space.starts_with(schemas) || !space.ends_with("/windowssettings")) {
			call.fail(error_invalid_parameter);
			return;
		}
		const auto name = lowered(to_utf8(call.wide(call[3])));
		const auto *found = contexts.find(call[1] ? call[1] : contexts.current(thread()));
		const auto *program = contexts.program_manifest();
		static const std::vector<ActivationContexts::Assembly::Setting> none;
		const auto &settings = found ? found->root.settings : program ? program->settings : none;
		const auto setting = std::find_if(settings.begin(), settings.end(), [&](const auto &one) { return lowered(one.space) == space && lowered(one.name) == name; });
		if (setting == settings.end()) {
			call.fail(error_key_not_found);
			return;
		}
		const auto text = from_utf8(setting->value);
		if (call[6])
			call.store_pointer(call[6], text.size() + 1);
		if (call.u32(5) <= text.size()) {
			call.fail(error_insufficient_buffer);
			return;
		}
		call.put_wide(call[4], text, call.u32(5));
		call.ret(1);
	});
	registry.add("RtlQueryInformationActiveActivationContext", 4, [&contexts, thread, write_basic_context](ApiCall &call) {
		if (call.u32(0) != 1) {
			call.ret(0xc0000002U);
			return;
		}
		const auto handle = contexts.current(thread());
		if (!write_basic_context(call, handle, call[1], call[2], call[3])) {
			call.ret(0xc0000023U);
			return;
		}
		if (auto *found = contexts.find(handle))
			++found->references;
		call.ret(0);
	});
	// FindActCtxSectionStringW answers the library redirection section: a library an assembly of the context in effect declares, with the
	// context and the assembly's place in it. The other sections have no entries.
	registry.add("FindActCtxSectionStringW", 5, [&context, &contexts, thread, redirection = std::make_shared<uint64_t>(0)](ApiCall &call) {
		constexpr uint32_t library_section = 2, return_context = 1;
		const auto handle = contexts.current(thread());
		const auto index = call.u32(2) == library_section && call[3] && call[4] ? contexts.library_roster(handle, to_utf8(call.wide(call[3], 260)))
			: std::nullopt;
		if (!index) {
			call.fail(14007);
			return;
		}
		// The entry is an ACTIVATION_CONTEXT_DATA_DLL_REDIRECTION without a path: the library is in its assembly's folder.
		if (!*redirection) {
			*redirection = context.allocator.allocate(20);
			call.store<uint32_t>(*redirection, 20);
		}
		const size_t width = call.pointer_width();
		const size_t size = std::min<size_t>(call.load<uint32_t>(call[4]), width == 4 ? 64 : 112);
		if (size > 4)
			call.write(call[4] + 4, std::vector<uint8_t>(size - 4, 0));
		call.store<uint32_t>(call[4] + 4, 1);
		call.store_pointer(call[4] + 8, *redirection);
		call.store<uint32_t>(call[4] + 8 + width, 20);
		if (call.u32(0) & return_context) {
			call.store_pointer(call[4] + 8 + width * 6, handle);
			if (auto *found = contexts.find(handle))
				++found->references;
		}
		call.store<uint32_t>(call[4] + 8 + width * 7, *index);
		call.ret(1);
	});
	// FindActCtxSectionGuid answers the COM server section and the CLR surrogate one: a class an assembly of the context in effect serves.
	// The entry is Raven's own, read by its COM and side-by-side libraries: its size, the kind of class (0 a library's, 1 managed, 2 a
	// surrogate), then the offset and length in bytes of the library, the type name, the textual identity of the assembly, the runtime
	// version, the program identifier and the threading model, each a terminated UTF-16 string after the header.
	registry.add("FindActCtxSectionGuid", 5, [&context, &contexts, thread, entries = std::make_shared<std::map<std::pair<uint64_t, std::string>,
		std::pair<uint64_t, uint32_t>>>()](ApiCall &call) {
		constexpr uint32_t server_section = 4, surrogate_section = 9, return_context = 1;
		const uint32_t section = call.u32(2);
		if ((section != server_section && section != surrogate_section) || !call[3] || !call[4]) {
			call.fail(14007);
			return;
		}
		const auto guid = call.read(call[3], 16);
		char text[40];
		std::snprintf(text, sizeof(text), "{%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x}", guid[3], guid[2], guid[1], guid[0],
			guid[5], guid[4], guid[7], guid[6], guid[8], guid[9], guid[10], guid[11], guid[12], guid[13], guid[14], guid[15]);
		const auto handle = contexts.current(thread());
		const auto served = contexts.served_class(handle, text);
		if (!served || (section == surrogate_section) != (served->entry.kind == ActivationContexts::Assembly::ComClass::surrogate)) {
			call.fail(14007);
			return;
		}
		auto &entry = (*entries)[{handle, text}];
		if (!entry.first) {
			const std::u16string strings[] = {served->module, from_utf8(served->entry.name), served->identity, from_utf8(served->entry.runtime),
				from_utf8(served->entry.progid), from_utf8(served->entry.threading)};
			std::vector<uint8_t> data(8 + std::size(strings) * 8);
			const auto put = [&](size_t at, uint32_t value) { std::memcpy(data.data() + at, &value, 4); };
			put(4, uint32_t(served->entry.kind));
			for (size_t index = 0; index < std::size(strings); ++index) {
				put(8 + index * 8, uint32_t(data.size()));
				put(12 + index * 8, uint32_t(strings[index].size() * 2));
				const auto *bytes = reinterpret_cast<const uint8_t *>(strings[index].c_str());
				data.insert(data.end(), bytes, bytes + (strings[index].size() + 1) * 2);
			}
			put(0, uint32_t(data.size()));
			entry = {context.allocator.allocate(data.size()), uint32_t(data.size())};
			if (!entry.first) {
				call.fail(8);
				return;
			}
			call.write(entry.first, data);
		}
		const size_t width = call.pointer_width();
		const size_t size = std::min<size_t>(call.load<uint32_t>(call[4]), width == 4 ? 64 : 112);
		if (size > 4)
			call.write(call[4] + 4, std::vector<uint8_t>(size - 4, 0));
		call.store<uint32_t>(call[4] + 4, 1);
		call.store_pointer(call[4] + 8, entry.first);
		call.store<uint32_t>(call[4] + 8 + width, entry.second);
		if (call.u32(0) & return_context) {
			call.store_pointer(call[4] + 8 + width * 6, handle);
			if (auto *found = contexts.find(handle))
				++found->references;
		}
		call.store<uint32_t>(call[4] + 8 + width * 7, served->roster);
		call.ret(1);
	});
}

}
