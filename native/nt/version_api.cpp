#include "kernel_context.h"
#include "nls.h"
#include "pe/resources.h"
#include "system_files.h"
#include "text.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <optional>
#include <span>

namespace raven {

namespace {

constexpr uint32_t rt_version = 16;

struct Node {
	size_t start, length;
	uint16_t value_length, type;
	std::u16string key;
	size_t value_offset, value_size, children;
};

std::optional<Node> read_node(std::span<const uint8_t> block, size_t at, size_t limit)
{
	if (at + 6 > limit || at % 4)
		return std::nullopt;
	Node node{};
	node.start = at;
	node.length = block[at] | block[at + 1] << 8;
	node.value_length = uint16_t(block[at + 2] | block[at + 3] << 8);
	node.type = uint16_t(block[at + 4] | block[at + 5] << 8);
	if (node.length < 6 || at + node.length > limit)
		return std::nullopt;
	size_t cursor = at + 6;
	while (cursor + 1 < at + node.length && (block[cursor] || block[cursor + 1])) {
		node.key.push_back(char16_t(block[cursor] | block[cursor + 1] << 8));
		cursor += 2;
	}
	cursor += 2;
	cursor = (cursor + 3) & ~size_t(3);
	node.value_offset = cursor;
	node.value_size = node.type == 1 ? size_t(node.value_length) * 2 : node.value_length;
	node.children = (cursor + node.value_size + 3) & ~size_t(3);
	if (node.children > at + node.length)
		node.children = at + node.length;
	return node;
}

// Follows a backslash-separated path through nested version blocks; returns the node it names.
std::optional<Node> find_node(std::span<const uint8_t> block, std::u16string_view path)
{
	auto node = read_node(block, 0, block.size());
	if (!node)
		return std::nullopt;
	while (!path.empty() && path.front() == u'\\')
		path.remove_prefix(1);
	while (!path.empty()) {
		const auto end = path.find(u'\\');
		const auto part = path.substr(0, end);
		path = end == path.npos ? std::u16string_view() : path.substr(end + 1);
		// Doubled separators name nothing, as Windows reads them: the .NET Framework writes its queries with them.
		if (part.empty())
			continue;
		bool found = false;
		size_t at = node->children;
		while (at + 6 <= node->start + node->length) {
			const auto child = read_node(block, at, node->start + node->length);
			if (!child)
				return std::nullopt;
			if (equal_fold(child->key, part)) {
				node = child;
				found = true;
				break;
			}
			at = (child->start + child->length + 3) & ~size_t(3);
		}
		if (!found)
			return std::nullopt;
	}
	return node;
}

}

namespace {

// One read: a stream iterator takes seconds over a library of hundreds of megabytes.
std::vector<uint8_t> whole_file(const std::filesystem::path &path)
{
	std::ifstream stream(path, std::ios::binary | std::ios::ate);
	const auto size = stream.tellg();
	std::vector<uint8_t> bytes(size > 0 ? static_cast<size_t>(size) : 0);
	stream.seekg(0);
	if (size > 0 && !stream.read(reinterpret_cast<char *>(bytes.data()), size))
		bytes.resize(static_cast<size_t>(stream.gcount()));
	return bytes;
}

std::optional<std::vector<uint8_t>> version_resource(std::span<const uint8_t> bytes, uint32_t &error)
{
	try {
		const PEImage image(bytes);
		for (const auto &resource : image.resources()) {
			const auto *type = std::get_if<uint32_t>(&resource.type);
			if (type && *type == rt_version) {
				const auto data = image.file_span(resource.data_address, resource.size);
				return std::vector<uint8_t>(data.begin(), data.end());
			}
		}
		error = 1813;
	} catch (const std::runtime_error &) {
		error = 193;
	}
	return std::nullopt;
}

// A file as COMPRESS.EXE makes it: runs of eight items, plain bytes or copies of earlier ones out of a window of 4096. Any other file is
// what it is.
std::vector<uint8_t> expanded(std::vector<uint8_t> bytes)
{
	static constexpr uint8_t magic[] = {'S', 'Z', 'D', 'D', 0x88, 0xf0, 0x27, 0x33, 'A'};
	if (bytes.size() < 14 || !std::equal(std::begin(magic), std::end(magic), bytes.begin()))
		return bytes;
	const size_t size = bytes[10] | bytes[11] << 8 | bytes[12] << 16 | size_t(bytes[13]) << 24;
	std::vector<uint8_t> window(4096, ' '), result;
	size_t place = 4096 - 16, at = 14;
	const auto put = [&](uint8_t byte) {
		result.push_back(byte);
		window[place] = byte;
		place = (place + 1) % window.size();
	};
	while (at < bytes.size() && result.size() < size) {
		const uint8_t plain = bytes[at++];
		for (int bit = 0; bit < 8 && at < bytes.size() && result.size() < size; ++bit) {
			if (plain >> bit & 1) {
				put(bytes[at++]);
				continue;
			}
			if (at + 1 >= bytes.size())
				return result;
			const size_t from = bytes[at] | size_t(bytes[at + 1] & 0xf0) << 4;
			const int length = (bytes[at + 1] & 15) + 3;
			at += 2;
			for (int i = 0; i < length && result.size() < size; ++i)
				put(window[(from + size_t(i)) % window.size()]);
		}
	}
	return result;
}

// What VerInstallFile compares of two files.
struct FileVersion {
	uint64_t version = 0;
	uint32_t type = 0, subtype = 0;
	uint16_t language = 0, page = 0;
};

std::optional<FileVersion> version_of(const std::vector<uint8_t> &bytes)
{
	uint32_t error = 0;
	const auto block = version_resource(bytes, error);
	const auto root = block ? find_node(*block, u"") : std::nullopt;
	if (!root || root->value_size < 52)
		return std::nullopt;
	const auto field = [&](size_t at) {
		uint32_t value;
		std::memcpy(&value, block->data() + root->value_offset + at, 4);
		return value;
	};
	FileVersion result{.version = uint64_t(field(8)) << 32 | field(12), .type = field(36), .subtype = field(40)};
	if (const auto translation = find_node(*block, u"VarFileInfo\\Translation"); translation && translation->value_size >= 4) {
		std::memcpy(&result.language, block->data() + translation->value_offset, 2);
		std::memcpy(&result.page, block->data() + translation->value_offset + 2, 2);
	}
	return result;
}

}

void register_version_api(ApiRegistry &registry, KernelContext &context)
{
	auto &paths = context.paths;
	auto &modules = context.modules;
	// The version resource of a file in the prefix, or a synthesized one for the Windows system libraries.
	const auto load = [&paths, &modules](ApiCall &call, std::u16string name) -> std::optional<std::vector<uint8_t>> {
		const auto resolved = paths.resolve(name);
		if (resolved && resolved->exists && std::filesystem::is_regular_file(resolved->host)) {
			uint32_t error = 0;
			// Mapped, not read: the resource is a few hundred bytes of a file that may be large.
			const auto file = ModuleBytes::map(resolved->host);
			if (auto block = version_resource(file ? std::span<const uint8_t>(*file) : std::span<const uint8_t>(), error))
				return block;
			call.set_last_error(error);
			return std::nullopt;
		}
		auto base = name.substr(name.find_last_of(u"\\/") == name.npos ? 0 : name.find_last_of(u"\\/") + 1);
		std::string lower = to_utf8(base);
		for (auto &character : lower)
			character = char(std::tolower(static_cast<unsigned char>(character)));
		if (modules.all().contains(lower))
			return system_version(widen_ascii(lower));
		call.set_last_error(resolved && !resolved->parent_exists ? 3 : 2);
		return std::nullopt;
	};
	// Names and query paths arrive in the character set of the function; a narrow one is widened one byte per character.
	const auto name_at = [](ApiCall &call, size_t index, bool ansi) {
		if (!ansi)
			return call.wide(call[index]);
		const auto narrow = call.narrow(call[index]);
		return std::u16string(narrow.begin(), narrow.end());
	};
	const auto store_pointer = [](ApiCall &call, uint64_t address, uint64_t value) { call.store_pointer(address, value); };
	const auto size_of = [load, name_at](ApiCall &call, bool ansi) {
		const auto data = load(call, name_at(call, 0, ansi));
		if (!data) {
			call.ret(0);
			return;
		}
		if (call[1]) call.store<uint32_t>(call[1], 0);
		// As Windows does, room for an ANSI copy of the strings follows the block, so VerQueryValueA can answer string queries.
		call.ret(data->size() * 2 + 4);
	};
	registry.add("GetFileVersionInfoSizeW", 2, [size_of](ApiCall &call) { size_of(call, false); });
	registry.add("GetFileVersionInfoSizeA", 2, [size_of](ApiCall &call) { size_of(call, true); });
	registry.add("GetFileVersionInfoSizeExW", 3, [load](ApiCall &call) {
		const auto data = load(call, call.wide(call[1]));
		if (call[2]) call.store<uint32_t>(call[2], 0);
		call.ret(data ? data->size() : 0);
	});
	const auto info_of = [load, name_at](ApiCall &call, size_t name_index, size_t length_index, size_t data_index, bool ansi) {
		auto data = load(call, name_at(call, name_index, ansi));
		if (!data) {
			call.ret(0);
			return;
		}
		const size_t capacity = call.u32(length_index);
		if (capacity < data->size()) {
			call.fail(122);
			return;
		}
		// The ANSI area after the block starts zeroed, as far as the caller's buffer reaches.
		const size_t extra = std::min(capacity, data->size() * 2 + 4) - data->size();
		data->resize(data->size() + extra, 0);
		call.write(call[data_index], *data);
		call.ret(1);
	};
	registry.add("GetFileVersionInfoW", 4, [info_of](ApiCall &call) { info_of(call, 0, 2, 3, false); });
	registry.add("GetFileVersionInfoA", 4, [info_of](ApiCall &call) { info_of(call, 0, 2, 3, true); });
	registry.add("GetFileVersionInfoExW", 5, [info_of](ApiCall &call) { info_of(call, 1, 3, 4, false); });
	registry.add("GetFileVersionInfoExA", 5, [info_of](ApiCall &call) { info_of(call, 1, 3, 4, true); });
	registry.add("GetFileVersionInfoSizeExA", 3, [load, name_at](ApiCall &call) {
		const auto data = load(call, name_at(call, 1, true));
		if (call[2]) call.store<uint32_t>(call[2], 0);
		call.ret(data ? data->size() * 2 + 4 : 0);
	});
	const auto joined = [](const std::u16string &folder, const std::u16string &name) {
		return folder.empty() || folder.ends_with(u'\\') || folder.ends_with(u'/') ? folder + name : folder + u"\\" + name;
	};
	const auto text_at = [](ApiCall &call, size_t index, bool wide) {
		return !call[index] ? std::u16string() : wide ? call.wide(call[index]) : from_ansi(call.narrow(call[index]), system_ansi_page());
	};
	const auto encoded = [](const std::u16string &text, bool wide) {
		std::vector<uint8_t> bytes;
		if (wide) {
			bytes.resize(text.size() * 2);
			std::memcpy(bytes.data(), text.data(), bytes.size());
		} else {
			const auto narrow = to_ansi(text, system_ansi_page());
			bytes.assign(narrow.begin(), narrow.end());
		}
		bytes.resize(bytes.size() + (wide ? 2 : 1));
		return bytes;
	};
	// Leaves the characters a text takes with its end at the count; false when the buffer holds fewer.
	const auto answer = [encoded](ApiCall &call, size_t buffer, size_t count, const std::u16string &text, bool wide) {
		if (!call[count])
			return true;
		const auto bytes = encoded(text, wide);
		const auto needed = uint32_t(bytes.size() / (wide ? 2 : 1)), room = call.load<uint32_t>(call[count]);
		call.store<uint32_t>(call[count], needed);
		if (room < needed)
			return false;
		if (call[buffer])
			call.write(call[buffer], bytes);
		return true;
	};
	for (const bool wide : {true, false}) {
		const std::string suffix = wide ? "W" : "A";
		// VerFindFile(flags, file, windows folder, program's folder, current folder, its size, recommended folder, its size)
		registry.add("VerFindFile" + suffix, 8, [&paths, joined, text_at, answer, wide](ApiCall &call) {
			constexpr uint32_t shared_file = 1, elsewhere = 1, small_buffer = 4;
			const std::u16string windows = u"C:\\Windows", system = u"C:\\Windows\\System32";
			const auto name = text_at(call, 1, wide), own = text_at(call, 3, wide);
			const bool shared = call.u32(0) & shared_file;
			const auto wanted = shared ? system : own;
			std::u16string current;
			for (const auto &folder : {wanted, windows, system, own}) {
				const auto found = !folder.empty() && !name.empty() ? paths.resolve(joined(folder, name)) : std::nullopt;
				if (found && found->exists) {
					current = folder;
					break;
				}
			}
			uint32_t result = equal_fold(current, wanted) && !current.empty() ? 0 : elsewhere;
			const bool told = answer(call, 4, 5, current, wide);
			if (!answer(call, 6, 7, wanted, wide) || !told)
				result |= small_buffer;
			call.ret(result);
		});
		// VerInstallFile(flags, source, name, source folder, destination, current folder, temporary file, its size)
		registry.add("VerInstallFile" + suffix, 8, [&paths, joined, text_at, answer, wide](ApiCall &call) {
			constexpr uint32_t force = 1, keep_old = 2;
			constexpr uint32_t temporary_left = 1, mismatch = 2, older = 4, other_language = 8, other_page = 0x10, other_type = 0x20, write_protected = 0x40,
				cannot_create = 0x800, cannot_delete_current = 0x2000, cannot_rename = 0x4000, cannot_read_source = 0x10000, small_buffer = 0x40000;
			const uint32_t flags = call.u32(0);
			const auto name = text_at(call, 1, wide), folder = text_at(call, 4, wide), current = text_at(call, 5, wide);
			const auto own = call[2] ? text_at(call, 2, wide) : name;
			auto source = paths.resolve(joined(text_at(call, 3, wide), name));
			// A compressed file has an underscore for the last letter of its name.
			if ((!source || !source->exists) && !name.empty())
				source = paths.resolve(joined(text_at(call, 3, wide), name.substr(0, name.size() - 1) + u"_"));
			std::error_code error;
			if (!source || !source->exists || !std::filesystem::is_regular_file(source->host, error)) {
				call.ret(cannot_read_source);
				return;
			}
			const auto target = paths.resolve(joined(folder, own));
			if (!target || !target->parent_exists || !target->writable) {
				call.ret(cannot_create);
				return;
			}
			const auto bytes = expanded(whole_file(source->host));
			uint32_t result = 0;
			if (target->exists) {
				if (const auto held = version_of(whole_file(target->host)); held && !(flags & force)) {
					const auto offered = version_of(bytes);
					if (!offered || offered->version < held->version)
						result |= mismatch | older;
					if (offered && offered->language != held->language)
						result |= mismatch | other_language;
					if (offered && offered->page != held->page)
						result |= mismatch | other_page;
					if (offered && (offered->type != held->type || offered->subtype != held->subtype))
						result |= mismatch | other_type;
				}
				if ((std::filesystem::status(target->host, error).permissions() & std::filesystem::perms::owner_write) == std::filesystem::perms::none) {
					call.ret(result | write_protected);
					return;
				}
			}
			std::u16string temporary;
			std::filesystem::path file;
			for (int number = 0; number < 1000; ++number) {
				const auto digits = std::to_string(1000 + number).substr(1);
				temporary = u"temp." + std::u16string(digits.begin(), digits.end());
				file = target->host.parent_path() / to_utf8(temporary);
				if (!std::filesystem::exists(file, error))
					break;
			}
			{
				std::ofstream stream(file, std::ios::binary | std::ios::trunc);
				stream.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
				if (!stream.flush()) {
					stream.close();
					std::filesystem::remove(file, error);
					call.ret(result | cannot_create);
					return;
				}
			}
			if (result) {
				// The program may put the file it was given the name of in place itself.
				call.ret(result | temporary_left | (answer(call, 6, 7, temporary, wide) ? 0 : small_buffer));
				return;
			}
			std::filesystem::last_write_time(file, std::filesystem::last_write_time(source->host, error), error);
			std::filesystem::rename(file, target->host, error);
			if (error) {
				call.ret(cannot_rename | temporary_left | (answer(call, 6, 7, temporary, wide) ? 0 : small_buffer));
				return;
			}
			const auto old = current.empty() ? std::nullopt : paths.resolve(joined(current, own));
			if (old && old->exists && !(flags & keep_old) && !std::filesystem::equivalent(old->host, target->host, error) &&
				(!old->writable || !std::filesystem::remove(old->host, error)))
				result |= cannot_delete_current;
			call.ret(result);
		});
	}
	const auto query = [name_at, store_pointer, &context](ApiCall &call, bool ansi) {
		if (!call[0] || !call[1]) {
			call.fail(87);
			return;
		}
		const size_t total = call.read(call[0], 2)[0] | call.read(call[0] + 1, 1)[0] << 8;
		const auto block = call.read(call[0], total);
		const auto path = ansi ? name_at(call, 1, true) : call.wide(call[1], 512);
		const auto node = find_node(block, path);
		if (!node) {
			call.fail(1813);
			return;
		}
		// A text value asked for through the ANSI function is converted into the area after the block, at the same offset, as Windows does.
		// The call is not told the buffer's size: the area is there when the caller sized it with GetFileVersionInfoSize, as it has to.
		if (ansi && node->type == 1) {
			const auto wide = call.read(call[0] + node->value_offset, size_t(node->value_length) * 2);
			std::u16string text;
			for (size_t i = 0; i + 1 < wide.size(); i += 2) {
				const char16_t c = char16_t(wide[i] | wide[i + 1] << 8);
				if (!c) break;
				text.push_back(c);
			}
			const auto encoded = encode_ansi(text, system_ansi_page());
			std::vector<uint8_t> narrow(encoded.begin(), encoded.end());
			narrow.push_back(0);
			const uint64_t target = call[0] + total + 4 + node->value_offset;
			call.write(target, narrow);
			if (call[2]) store_pointer(call, call[2], target);
			if (call[3]) call.store<uint32_t>(call[3], uint32_t(narrow.size()));
			call.ret(1);
			return;
		}
		if (call[2]) store_pointer(call, call[2], call[0] + node->value_offset);
		if (call[3]) call.store<uint32_t>(call[3], node->type == 1 ? node->value_length : uint32_t(node->value_size));
		call.ret(1);
	};
	registry.add("VerQueryValueW", 4, [query](ApiCall &call) { query(call, false); });
	registry.add("VerQueryValueA", 4, [query](ApiCall &call) { query(call, true); });
}

}
