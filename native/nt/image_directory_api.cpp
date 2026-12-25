#include "kernel_context.h"
#include "text.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <optional>

// The calls of dbghelp.dll on loaded images: their data directories and what is known of a module without symbol files.

namespace raven {

namespace {

constexpr uint32_t error_invalid_parameter = 87, error_module_not_found = 126, error_invalid_address = 487;

uint64_t serve(const ApiRegistry &registry, ApiCall &call, std::string_view name, std::vector<uint64_t> arguments)
{
	auto inner = call.with(std::move(arguments));
	registry.handler(name)(inner);
	return inner.result;
}

// Where the headers of an image have what the calls below give, over the program's own memory.
class ImageHeaders {
public:
	ImageHeaders(ApiCall &call, uint64_t base) : call(call)
	{
		constexpr uint16_t dos = 0x5a4d;
		constexpr uint32_t portable = 0x4550;
		if (!base || call.load<uint16_t>(base) != dos)
			return;
		const auto at = base + call.load<uint32_t>(base + 0x3c);
		header = call.load<uint32_t>(at) == portable ? at : 0;
	}
	explicit operator bool() const { return header != 0; }
	uint32_t stamp() const { return call.load<uint32_t>(header + 8); }
	uint32_t image_size() const { return call.load<uint32_t>(optional() + 56); }
	uint32_t checksum() const { return call.load<uint32_t>(optional() + 64); }
	// The address and size of a directory; nothing for one the image does not have.
	std::pair<uint32_t, uint32_t> directory(uint32_t index) const
	{
		const uint64_t count = optional() + (wide() ? 108 : 92);
		if (index >= std::min(16U, call.load<uint32_t>(count)))
			return {};
		return {call.load<uint32_t>(count + 4 + index * 8), call.load<uint32_t>(count + 8 + index * 8)};
	}
	// The section an address is in, and how far into the file it is when the file is mapped as it is.
	struct Place {
		uint64_t section = 0;
		uint32_t file_offset = 0;
	};
	Place place(uint32_t address) const
	{
		constexpr uint64_t section_size = 40;
		const uint32_t sections = call.load<uint16_t>(header + 6);
		const uint64_t first = optional() + call.load<uint16_t>(header + 20);
		for (uint32_t index = 0; index < sections; ++index) {
			const uint64_t section = first + index * section_size;
			const uint32_t start = call.load<uint32_t>(section + 12), size = std::max(call.load<uint32_t>(section + 8), call.load<uint32_t>(section + 16));
			if (address >= start && address - start < size)
				return {section, call.load<uint32_t>(section + 20) + (address - start)};
		}
		// The headers are where the file has them.
		return {0, address};
	}

private:
	uint64_t optional() const { return header + 24; }
	bool wide() const { return call.load<uint16_t>(optional()) == 0x20b; }

	ApiCall &call;
	uint64_t header = 0;
};

void directory_data(ApiCall &call, uint64_t found_section)
{
	if (found_section)
		call.store_pointer(found_section, 0);
	const ImageHeaders image(call, call[0]);
	const auto [address, size] = image ? image.directory(call.u32(2) & 0xffff) : std::pair<uint32_t, uint32_t>();
	if (call[3])
		call.store<uint32_t>(call[3], size);
	if (!address) {
		call.fail(image ? 0 : error_invalid_parameter);
		return;
	}
	const auto [section, offset] = image.place(address);
	if (found_section)
		call.store_pointer(found_section, section);
	call.ret(call[0] + ((call.u32(1) & 0xff) ? address : offset));
}

// IMAGEHLP_MODULE64: the size the caller gives says which of its versions it is, and nothing is written past it.
void describe_module(const ApiRegistry &registry, ApiCall &call, bool wide)
{
	const size_t second = call.pointer_width() == 4 ? 2 : 1;
	const uint64_t address = second == 2 ? call[1] | call[2] << 32 : call[1], result = call[second + 1];
	const uint32_t unit = wide ? 2 : 1, name_at = 36, image_at = name_at + 32 * unit, loaded_at = image_at + 256 * unit;
	const uint32_t room = result ? call.load<uint32_t>(result) : 0;
	if (room < loaded_at) {
		call.fail(error_invalid_parameter);
		return;
	}
	constexpr uint32_t from_address = 4, keep_count = 2;
	const auto module = call.lend(std::vector<uint8_t>(8)), path_at = call.lend(std::vector<uint8_t>(1024));
	if (!serve(registry, call, "GetModuleHandleExW", {from_address | keep_count, address, module})) {
		call.fail(error_module_not_found);
		return;
	}
	const uint64_t base = call.load_pointer(module);
	const ImageHeaders image(call, base);
	if (!image) {
		call.fail(error_invalid_address);
		return;
	}
	serve(registry, call, "GetModuleFileNameW", {base, path_at, 512});
	const auto path = call.wide(path_at);
	auto name = path.substr(path.rfind(u'\\') + 1);
	name = name.substr(0, std::min<size_t>(name.rfind(u'.'), 31));
	std::vector<uint8_t> rest(room - 8);
	call.write(result + 8, rest);
	call.store<uint64_t>(result + 8, base);
	call.store<uint32_t>(result + 16, image.image_size());
	call.store<uint32_t>(result + 20, image.stamp());
	call.store<uint32_t>(result + 24, image.checksum());
	const auto put = [&](uint32_t at, const std::u16string &text, uint32_t capacity) {
		if (room < at + capacity * unit)
			return;
		if (wide)
			call.put_wide(result + at, text, capacity);
		else
			call.put_narrow(result + at, to_ansi(text, system_ansi_page()), capacity);
	};
	put(name_at, name, 32);
	put(image_at, path, 256);
	put(loaded_at, path, 256);
	call.ret(1);
}

// What a symbol server files a program or its symbols under.
struct FileIndex {
	uint32_t stamp = 0, size = 0;
	std::array<uint8_t, 16> guid{};
	uint32_t signature = 0, age = 0;
	std::string symbols;
	bool stripped = false;
};

std::vector<uint8_t> part_of(std::ifstream &file, uint64_t at, size_t size)
{
	std::vector<uint8_t> bytes(size);
	file.clear();
	file.seekg(std::streamoff(at));
	file.read(reinterpret_cast<char *>(bytes.data()), std::streamsize(size));
	bytes.resize(size_t(std::max<std::streamsize>(0, file.gcount())));
	return bytes;
}

uint32_t word_at(const std::vector<uint8_t> &bytes, size_t at)
{
	uint32_t word = 0;
	if (at + sizeof word <= bytes.size())
		std::memcpy(&word, bytes.data() + at, sizeof word);
	return word;
}

// The program database of the CodeView record a program carries: the identity of its symbols and the file they were written to.
void index_code_view(std::ifstream &file, uint32_t at, uint32_t size, FileIndex &index)
{
	constexpr uint32_t rsds = 0x53445352, largest = 4096;
	const auto record = part_of(file, at, std::min(size, largest));
	if (record.size() < 24 || word_at(record, 0) != rsds)
		return;
	std::copy_n(record.begin() + 4, 16, index.guid.begin());
	index.age = word_at(record, 20);
	index.symbols.assign(reinterpret_cast<const char *>(record.data()) + 24, record.size() - 24);
	index.symbols.resize(std::strlen(index.symbols.c_str()));
}

std::optional<FileIndex> index_program(std::ifstream &file)
{
	constexpr uint32_t portable = 0x4550, debug_directory = 6, code_view = 2, entry_size = 28, section_size = 40;
	const auto start = part_of(file, 0, 0x40);
	const uint32_t header_at = word_at(start, 0x3c);
	const auto header = part_of(file, header_at, 24 + 240);
	if (word_at(header, 0) != portable || header.size() < 24 + 96)
		return std::nullopt;
	FileIndex index;
	index.stamp = word_at(header, 8);
	index.size = word_at(header, 24 + 56);
	index.stripped = (word_at(header, 20) >> 16) & 0x200;
	const bool wide = (word_at(header, 24) & 0xffff) == 0x20b;
	const size_t count_at = 24 + (wide ? 108 : 92);
	const uint32_t address = word_at(header, count_at + 4 + debug_directory * 8), size = word_at(header, count_at + 8 + debug_directory * 8);
	if (word_at(header, count_at) <= debug_directory || !address)
		return index;
	const uint32_t sections = word_at(header, 4) >> 16;
	const auto table = part_of(file, header_at + 24 + (word_at(header, 20) & 0xffff), size_t(sections) * section_size);
	for (uint32_t section = 0; section < sections; ++section) {
		const uint32_t first = word_at(table, section * section_size + 12), length = word_at(table, section * section_size + 16);
		if (address < first || address - first >= length)
			continue;
		const auto entries = part_of(file, word_at(table, section * section_size + 20) + (address - first), std::min(size, 64 * entry_size));
		for (size_t entry = 0; entry + entry_size <= entries.size(); entry += entry_size)
			if (word_at(entries, entry + 12) == code_view)
				index_code_view(file, word_at(entries, entry + 24), word_at(entries, entry + 16), index);
	}
	return index;
}

// A program database is a file of streams in blocks: the first block tells where the list of streams is, and the second stream starts
// with the version, the signature, the age and the identity.
std::optional<FileIndex> index_database(std::ifstream &file)
{
	constexpr std::string_view magic = "Microsoft C/C++ MSF 7.00\r\n\x1a" "DS";
	const auto start = part_of(file, 0, 56);
	const uint32_t block = word_at(start, 32), directory_size = word_at(start, 44);
	if (start.size() < 56 || std::memcmp(start.data(), magic.data(), magic.size()) || block < 512 || block > 65536 || directory_size < 12)
		return std::nullopt;
	const auto blocks = part_of(file, uint64_t(word_at(start, 52)) * block, std::min<uint64_t>(block, (directory_size + block - 1) / block * 4ULL));
	std::vector<uint8_t> directory;
	for (size_t at = 0; at + 4 <= blocks.size(); at += 4) {
		const auto bytes = part_of(file, uint64_t(word_at(blocks, at)) * block, block);
		directory.insert(directory.end(), bytes.begin(), bytes.end());
	}
	const uint32_t streams = word_at(directory, 0), first = word_at(directory, 4);
	if (streams < 2)
		return std::nullopt;
	const uint64_t first_blocks = first == UINT32_MAX ? 0 : (uint64_t(first) + block - 1) / block;
	const auto information = part_of(file, uint64_t(word_at(directory, size_t(4 + 4ULL * streams + 4 * first_blocks))) * block, 28);
	if (information.size() < 28)
		return std::nullopt;
	FileIndex index;
	index.signature = word_at(information, 4);
	index.age = word_at(information, 8);
	std::copy_n(information.begin() + 12, 16, index.guid.begin());
	return index;
}

// SymSrvGetFileIndexInfo(file, SYMSRV_INDEX_INFO, flags): the names in it are 261 characters long.
void file_index(KernelContext &context, ApiCall &call, bool wide)
{
	constexpr uint32_t error_file_not_found = 2, error_bad_format = 11, name_length = 261;
	const uint32_t unit = wide ? 2 : 1, name_size = name_length * unit;
	const uint32_t stripped_at = (4 + name_size + 3) & ~3U, symbols_at = stripped_at + 12 + name_size, guid_at = (symbols_at + name_size + 3) & ~3U;
	if (!call[0] || !call[1] || call.u32(2) || call.load<uint32_t>(call[1]) < guid_at + 24)
		return call.fail(error_invalid_parameter);
	const auto name = wide ? call.wide(call[0]) : from_ansi(call.narrow(call[0]), system_ansi_page());
	const auto path = context.paths.resolve(name);
	if (!path || path->denied || !path->exists)
		return call.fail(error_file_not_found);
	std::ifstream file(path->host, std::ios::binary);
	auto index = index_program(file);
	if (!index)
		index = index_database(file);
	if (!index)
		return call.fail(error_bad_format);
	const auto put = [&](uint32_t at, const std::u16string &text) {
		if (wide)
			call.put_wide(call[1] + at, text, name_length);
		else
			call.put_narrow(call[1] + at, to_ansi(text, system_ansi_page()), name_length);
	};
	put(4, name.substr(name.find_last_of(u"\\/") + 1));
	call.store<uint32_t>(call[1] + stripped_at, index->stripped);
	call.store<uint32_t>(call[1] + stripped_at + 4, index->stamp);
	call.store<uint32_t>(call[1] + stripped_at + 8, index->size);
	put(stripped_at + 12, u"");
	put(symbols_at, from_utf8(index->symbols));
	call.write(call[1] + guid_at, index->guid);
	call.store<uint32_t>(call[1] + guid_at + 16, index->signature);
	call.store<uint32_t>(call[1] + guid_at + 20, index->age);
	call.ret(1);
}

}

void register_image_directory_api(ApiRegistry &registry, KernelContext &context)
{
	registry.add("SymSrvGetFileIndexInfo", 3, [&context](ApiCall &call) { file_index(context, call, false); });
	registry.add("SymSrvGetFileIndexInfoW", 3, [&context](ApiCall &call) { file_index(context, call, true); });
	// ImageDirectoryEntryToData(base, loaded as an image, entry, size), and the section it is in.
	registry.add("ImageDirectoryEntryToData", 4, [](ApiCall &call) { directory_data(call, 0); });
	registry.add("ImageDirectoryEntryToDataEx", 5, [](ApiCall &call) { directory_data(call, call[4]); });
	registry.add("SymGetModuleInfo64", 4, [&registry](ApiCall &call) { describe_module(registry, call, false); });
	registry.add("SymGetModuleInfoW64", 4, [&registry](ApiCall &call) { describe_module(registry, call, true); });
	// Modules are looked up as they are asked for, so there is no list to take one from or to bring up to date.
	registry.add("SymUnloadModule64", 3, [](ApiCall &call) { call.ret(1); });
	registry.add("SymUnloadModule", 2, [](ApiCall &call) { call.ret(1); });
	registry.add("SymRefreshModuleList", 1, [](ApiCall &call) { call.ret(1); });
}

}
