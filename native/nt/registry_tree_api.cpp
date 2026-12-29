#include "access_token.h"
#include "hive_file.h"
#include "kernel_context.h"
#include "pe/resources.h"
#include "registry.h"
#include "text.h"

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>

#include <sys/stat.h>

// The registry functions that work on whole branches: copied, renamed, kept in files and loaded from them; and the shorter forms of the
// calls on one value.

namespace raven {

namespace {

constexpr uint32_t error_file_not_found = 2, error_path_not_found = 3, error_access_denied = 5, error_bad_net_path = 53, error_invalid_parameter = 87, error_already_exists = 183,
	error_more_data = 234, error_bad_database = 1009, error_resource_type_not_found = 1813, error_resource_name_not_found = 1814;
constexpr uint32_t type_text = 1, type_expanded_text = 2;

// An open key, closed at the end of its scope; a call without a subkey works on the key it was given.
class Branch {
public:
	Branch(NativeRegistry &hive, uint64_t key) : hive(hive), key(key) {}
	Branch(const Branch &) = delete;
	~Branch()
	{
		if (opened)
			hive.close(key);
	}
	uint32_t open(const std::u16string &path)
	{
		return path.empty() ? 0 : take(hive.open(key, path, made));
	}
	uint32_t create(const std::u16string &path)
	{
		uint32_t disposition = 0;
		return path.empty() ? 0 : take(hive.create(key, path, made, disposition));
	}

	NativeRegistry &hive;
	uint64_t key;

private:
	uint32_t take(uint32_t status)
	{
		if (!status) {
			key = made;
			opened = true;
		}
		return status;
	}
	uint64_t made = 0;
	bool opened = false;
};

std::vector<uint8_t> file_bytes(const std::filesystem::path &path)
{
	std::ifstream stream(path, std::ios::binary | std::ios::ate);
	const auto size = stream.tellg();
	std::vector<uint8_t> bytes(size > 0 ? size_t(size) : 0);
	stream.seekg(0);
	if (size <= 0 || !stream.read(reinterpret_cast<char *>(bytes.data()), size))
		return {};
	return bytes;
}

bool write_file(const std::filesystem::path &path, const std::vector<uint8_t> &bytes)
{
	std::ofstream stream(path, std::ios::binary | std::ios::trunc);
	stream.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
	return bool(stream.flush());
}

// The string of a number in a library's string tables, which hold sixteen each; the error when there is none.
uint32_t library_text(const std::filesystem::path &path, uint32_t number, std::u16string &out)
{
	const auto bytes = file_bytes(path);
	try {
		const PEImage image(bytes);
		for (const auto &resource : image.resources(6)) {
			const auto *name = std::get_if<uint32_t>(&resource.name);
			if (!name || *name != (number >> 4) + 1)
				continue;
			const auto table = image.file_span(resource.data_address, resource.size);
			size_t at = 0;
			for (uint32_t index = 0; at + 2 <= table.size(); ++index) {
				const size_t length = size_t(table[at] | table[at + 1] << 8) * 2;
				at += 2;
				if (length > table.size() - at)
					break;
				if (index == (number & 15)) {
					out.resize(length / 2);
					std::memcpy(out.data(), table.data() + at, length);
					return length ? 0 : error_resource_name_not_found;
				}
				at += length;
			}
			return error_resource_name_not_found;
		}
		return error_resource_type_not_found;
	} catch (const std::runtime_error &) {
		return 193;
	}
}

// The files loaded under HKEY_LOCAL_MACHINE and HKEY_USERS, by the key that shows them: unloading one writes back what changed.
struct LoadedHives {
	std::mutex lock;
	std::map<std::pair<uint64_t, std::u16string>, std::filesystem::path> files;
};

std::u16string folded(std::u16string text)
{
	for (auto &character : text)
		character = fold_case(character);
	return text;
}

}

void register_registry_tree_api(ApiRegistry &registry, KernelContext &context, NativeRegistry &hive)
{
	const bool wow64 = context.process.mode() == NativeMode::x86;
	const auto loaded = std::make_shared<LoadedHives>();
	// The views for 32-bit and 64-bit programs do not reflect each other since Windows 7.
	registry.add("RegQueryReflectionKey", 2, [](ApiCall &call) {
		if (!call[1]) {
			call.ret(error_invalid_parameter);
			return;
		}
		call.store<uint32_t>(call[1], 1);
		call.ret(0);
	});
	for (const char *name : {"RegDisableReflectionKey", "RegEnableReflectionKey"})
		registry.add(name, 1, [](ApiCall &call) { call.ret(0); });
	// RegOpenUserClassesRoot(token, options, access, key): the one user's classes, over those of the machine.
	registry.add("RegOpenUserClassesRoot", 4, [&hive, &context](ApiCall &call) {
		if (!call[3] || call.u32(1) || !context.objects.object_as<AccessToken>(call[0])) {
			call.ret(call[3] && !call.u32(1) ? 6 : error_invalid_parameter);
			return;
		}
		uint64_t key = 0;
		const auto status = hive.open(0x80000000ULL, u"", key);
		if (!status)
			call.store_pointer(call[3], key);
		call.ret(status);
	});
	for (const bool wide : {true, false}) {
		const std::string letter = wide ? "W" : "A";
		const auto text = [wide](ApiCall &call, size_t index) {
			return !call[index] ? std::u16string() : wide ? call.wide(call[index], 16384) : from_ansi(call.narrow(call[index], 16384), system_ansi_page());
		};
		const auto subkey = [&hive, wow64, text](ApiCall &call, size_t index) { return registry_view(hive, wow64, call[0], text(call, index), 0); };
		// RegSetValue(key, subkey, type, text, size) keeps a text as the subkey's default value, whatever size the caller tells.
		registry.add("RegSetValue" + letter, 5, [&hive, text, subkey](ApiCall &call) {
			if (call.u32(2) != type_text || !call[3]) {
				call.ret(error_invalid_parameter);
				return;
			}
			Branch branch(hive, call[0]);
			const auto status = branch.create(subkey(call, 1));
			const auto value = text(call, 3) + u'\0';
			call.ret(status ? status : hive.set(branch.key, u"", type_text, std::span(reinterpret_cast<const uint8_t *>(value.data()), value.size() * 2)));
		});
		registry.add("RegDeleteKeyValue" + letter, 3, [&hive, text, subkey](ApiCall &call) {
			Branch branch(hive, call[0]);
			const auto status = branch.open(subkey(call, 1));
			call.ret(status ? status : hive.remove_value(branch.key, text(call, 2)));
		});
		// RegCopyTree(source, subkey, destination): what the source holds is read whole first, so it may be copied below itself.
		registry.add("RegCopyTree" + letter, 3, [&hive, subkey](ApiCall &call) {
			Branch branch(hive, call[0]);
			const auto status = branch.open(subkey(call, 1));
			call.ret(status ? status : write_branch(hive, call[2], read_branch(hive, branch.key)));
		});
		// The registry of this computer alone can be reached.
		registry.add("RegConnectRegistry" + letter, 3, [text, &registry](ApiCall &call) {
			auto computer = text(call, 0);
			computer.erase(0, computer.find_first_not_of(u'\\'));
			const auto known = registry.find("GetComputerNameW");
			const auto size = call.lend({0, 1, 0, 0}), name = call.lend(std::vector<uint8_t>(512));
			auto ask = call.with({name, size});
			if (known)
				known->second(ask);
			if (!computer.empty() && computer != u"." && folded(computer) != folded(call.wide(name))) {
				call.ret(error_bad_net_path);
				return;
			}
			call.store_pointer(call[2], call[1]);
			call.ret(0);
		});
		const auto save = [&hive, &context, text](ApiCall &call) {
			const auto resolved = context.paths.resolve(text(call, 1));
			NativeRegistry::Info info;
			const auto status = hive.info(call[0], info);
			if (status || !resolved || !resolved->parent_exists || resolved->exists) {
				call.ret(status ? status : !resolved || !resolved->parent_exists ? error_path_not_found : error_already_exists);
				return;
			}
			auto branch = read_branch(hive, call[0]);
			branch.name = info.path.substr(info.path.find_last_of(u'\\') + 1);
			call.ret(write_file(resolved->host, hive_image(branch)) ? 0 : error_access_denied);
		};
		registry.add("RegSaveKey" + letter, 3, save);
		registry.add("RegSaveKeyEx" + letter, 4, save);
		const auto read = [&context, text](ApiCall &call, size_t index, HiveKey &branch, std::filesystem::path &path) -> uint32_t {
			const auto resolved = context.paths.resolve(text(call, index));
			if (!resolved || !resolved->exists)
				return resolved && resolved->parent_exists ? error_file_not_found : error_path_not_found;
			auto parsed = parse_hive(file_bytes(resolved->host));
			if (!parsed)
				return error_bad_database;
			branch = std::move(*parsed);
			path = resolved->host;
			return 0;
		};
		// RegRestoreKey(key, file, flags): the key ends up with what the file holds and nothing else.
		registry.add("RegRestoreKey" + letter, 3, [&hive, read](ApiCall &call) {
			HiveKey branch;
			std::filesystem::path path;
			auto status = read(call, 1, branch, path);
			if (!status)
				status = hive.remove_tree(call[0], u"");
			call.ret(status ? status : write_branch(hive, call[0], branch));
		});
		registry.add("RegLoadKey" + letter, 3, [&hive, loaded, read, text](ApiCall &call) {
			const auto name = text(call, 1);
			if ((uint32_t(call[0]) != 0x80000002U && uint32_t(call[0]) != 0x80000003U) || name.empty()) {
				call.ret(error_invalid_parameter);
				return;
			}
			HiveKey branch;
			std::filesystem::path path;
			auto status = read(call, 2, branch, path);
			const std::lock_guard guard(loaded->lock);
			const std::pair place{uint64_t(uint32_t(call[0])), folded(name)};
			if (!status && loaded->files.contains(place))
				status = error_already_exists;
			Branch shown(hive, call[0]);
			if (!status)
				status = shown.create(name);
			if (!status)
				status = write_branch(hive, shown.key, branch);
			if (!status)
				loaded->files[place] = path;
			call.ret(status);
		});
		// RegLoadAppKey(file, key, access, options, reserved): a hive only the program sees, through the key given. One that has no file yet
		// starts empty. Loaded again while it is open, the same file gives the same hive.
		registry.add("RegLoadAppKey" + letter, 5, [&hive, &context, text](ApiCall &call) {
			constexpr uint32_t process_only = 1;
			if (!call[0] || !call[1] || (call.u32(3) & ~process_only) || call.u32(4)) {
				call.ret(error_invalid_parameter);
				return;
			}
			const auto resolved = context.paths.resolve(text(call, 0));
			if (!resolved || !resolved->parent_exists) {
				call.ret(error_path_not_found);
				return;
			}
			const auto path = resolved->host;
			std::error_code error;
			if ((!resolved->exists || !std::filesystem::file_size(path, error)) && !error && !write_file(path, hive_image({}))) {
				call.ret(error_access_denied);
				return;
			}
			struct stat file{};
			if (::stat(path.c_str(), &file)) {
				call.ret(error_file_not_found);
				return;
			}
			const auto fill = [&hive, &path](uint64_t key) {
				const auto branch = parse_hive(file_bytes(path));
				return branch ? write_branch(hive, key, *branch) : error_bad_database;
			};
			const auto store = [&hive, path](uint64_t key) { (void)write_file(path, hive_image(read_branch(hive, key))); };
			uint64_t key = 0;
			const auto status = hive.open_private(from_utf8(std::to_string(file.st_dev) + "-" + std::to_string(file.st_ino)), fill, store, key);
			if (!status)
				call.store_pointer(call[1], key);
			call.ret(status);
		});
		registry.add("RegUnLoadKey" + letter, 2, [&hive, loaded, text](ApiCall &call) {
			const auto name = text(call, 1);
			const std::lock_guard guard(loaded->lock);
			const auto file = loaded->files.find({uint64_t(uint32_t(call[0])), folded(name)});
			if (file == loaded->files.end()) {
				call.ret(error_invalid_parameter);
				return;
			}
			uint32_t status = 0;
			{
				Branch shown(hive, call[0]);
				status = shown.open(name);
				if (!status) {
					auto branch = read_branch(hive, shown.key);
					branch.name = name;
					status = write_file(file->second, hive_image(branch)) ? 0 : error_access_denied;
				}
			}
			if (!status)
				status = hive.remove_tree(call[0], name);
			if (!status)
				loaded->files.erase(file);
			call.ret(status);
		});
		// RegLoadMUIString(key, value, buffer, size, needed, flags, directory): "@library,-number" names a string of a library, any other text
		// is the string itself.
		registry.add("RegLoadMUIString" + letter, 7, [&hive, &context, &registry, text, wide](ApiCall &call) {
			constexpr uint32_t cut = 1;
			uint32_t type = 0;
			std::vector<uint8_t> data;
			if (const auto status = hive.query(call[0], text(call, 1), type, data); status || (type != type_text && type != type_expanded_text)) {
				call.ret(status ? status : error_file_not_found);
				return;
			}
			std::u16string value(data.size() / 2, 0);
			std::memcpy(value.data(), data.data(), value.size() * 2);
			value = value.substr(0, value.find(u'\0'));
			if (value.starts_with(u'@')) {
				const auto comma = value.rfind(u",-");
				if (comma == value.npos) {
					call.ret(error_invalid_parameter);
					return;
				}
				const auto number = uint32_t(std::strtoul(to_utf8(value.substr(comma + 2)).c_str(), nullptr, 10));
				const auto lend = [&call](const std::u16string &word) {
					std::vector<uint8_t> bytes((word.size() + 1) * 2);
					std::memcpy(bytes.data(), word.data(), word.size() * 2);
					return call.lend(std::move(bytes));
				};
				const auto expanded = call.lend(std::vector<uint8_t>(65536));
				auto expand = call.with({lend(value.substr(1, comma - 1)), expanded, 32768});
				registry.handler("ExpandEnvironmentStringsW")(expand);
				auto library = call.wide(expanded);
				if (library.find_first_of(u"\\/") == library.npos)
					library = (call[6] ? text(call, 6) : std::u16string(u"C:\\Windows\\System32")) + u'\\' + library;
				const auto resolved = context.paths.resolve(library);
				const auto status = resolved && resolved->exists ? library_text(resolved->host, number, value) : error_file_not_found;
				if (status) {
					call.ret(status);
					return;
				}
			}
			const std::string narrow = wide ? std::string() : to_ansi(value, system_ansi_page());
			const uint32_t unit = wide ? 2 : 1, needed = uint32_t((wide ? value.size() : narrow.size()) + 1) * unit, size = call.u32(3);
			if (call[4])
				call.store<uint32_t>(call[4], needed);
			if (size < needed && (!(call.u32(5) & cut) || size < unit || !call[2])) {
				call.ret(error_more_data);
				return;
			}
			const size_t kept = std::min(size, needed) / unit;
			if (call[2] && wide)
				call.put_wide(call[2], std::u16string_view(value).substr(0, kept - 1), kept);
			else if (call[2])
				call.put_narrow(call[2], std::string_view(narrow).substr(0, kept - 1), kept);
			call.ret(0);
		});
	}
	// RegRenameKey(key, subkey, name): the key and all it holds move to the new name beside the old one.
	registry.add("RegRenameKey", 3, [&hive, wow64](ApiCall &call) {
		const auto path = call[1] ? registry_view(hive, wow64, call[0], call.wide(call[1], 16384), 0) : std::u16string();
		const auto name = call[2] ? call.wide(call[2], 256) : std::u16string();
		if (path.empty() || name.empty() || name.find(u'\\') != name.npos) {
			call.ret(error_invalid_parameter);
			return;
		}
		const auto parent = path.find_last_of(u'\\');
		const auto renamed = (parent == path.npos ? std::u16string() : path.substr(0, parent + 1)) + name;
		HiveKey content;
		uint32_t status = 0;
		{
			Branch source(hive, call[0]), target(hive, call[0]);
			status = source.open(path);
			if (!status && !target.open(renamed))
				status = error_already_exists;
			if (!status)
				content = read_branch(hive, source.key);
		}
		if (!status) {
			Branch target(hive, call[0]);
			status = target.create(renamed);
			if (!status)
				status = write_branch(hive, target.key, content);
		}
		call.ret(status ? status : hive.remove_tree(call[0], path));
	});
	// Keys keep no descriptor of their own: a new one is accepted for any key that is open, as for the runtime's other objects.
	registry.add("RegSetKeySecurity", 3, [&hive](ApiCall &call) {
		NativeRegistry::Info info;
		call.ret(!call[2] ? error_invalid_parameter : hive.info(call[0], info));
	});
	// RegQueryMultipleValues(key, values, count, buffer, size): the data one after another in the buffer, each VALENT saying where its own is.
	registry.add("RegQueryMultipleValuesW", 5, [&hive](ApiCall &call) {
		const size_t width = call.pointer_width(), record = 4 * width;
		std::vector<std::pair<uint32_t, std::vector<uint8_t>>> found(call.u32(2));
		size_t total = 0;
		for (size_t index = 0; index < found.size(); ++index) {
			const auto name = call.load_pointer(call[1] + index * record);
			if (const auto status = hive.query(call[0], name ? call.wide(name, 16384) : std::u16string(), found[index].first, found[index].second)) {
				call.ret(status);
				return;
			}
			total += (found[index].second.size() + 3) / 4 * 4;
		}
		const uint32_t capacity = call.load<uint32_t>(call[4]);
		call.store<uint32_t>(call[4], uint32_t(total));
		if (!call[3] || capacity < total) {
			call.ret(error_more_data);
			return;
		}
		uint64_t at = call[3];
		for (size_t index = 0; index < found.size(); ++index) {
			const auto &[type, data] = found[index];
			const auto place = call[1] + index * record;
			call.store<uint32_t>(place + width, uint32_t(data.size()));
			call.store_pointer(place + 2 * width, at);
			call.store<uint32_t>(place + 3 * width, type);
			if (!data.empty())
				call.write(at, data);
			at += (data.size() + 3) / 4 * 4;
		}
		call.ret(0);
	});
}

}
