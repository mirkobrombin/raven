// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.
#include "system_files.h"
#include "system_exports.h"
#include "text.h"

#include <algorithm>
#include <fstream>
#include <map>
#include <string>
#include <unistd.h>

namespace raven {

namespace {

void put16(std::vector<uint8_t> &bytes, uint16_t value)
{
	bytes.push_back(uint8_t(value));
	bytes.push_back(uint8_t(value >> 8));
}

void put32(std::vector<uint8_t> &bytes, uint32_t value)
{
	put16(bytes, uint16_t(value));
	put16(bytes, uint16_t(value >> 16));
}

void align(std::vector<uint8_t> &bytes)
{
	while (bytes.size() % 4)
		bytes.push_back(0);
}

// One VS_VERSIONINFO-style node: header, key, optional value, children; lengths are patched when the node ends.
size_t begin_block(std::vector<uint8_t> &bytes, std::u16string_view key, uint16_t value_length, uint16_t type)
{
	align(bytes);
	const size_t start = bytes.size();
	put16(bytes, 0);
	put16(bytes, value_length);
	put16(bytes, type);
	for (const auto character : key)
		put16(bytes, character);
	put16(bytes, 0);
	align(bytes);
	return start;
}

void end_block(std::vector<uint8_t> &bytes, size_t start)
{
	const uint16_t length = uint16_t(bytes.size() - start);
	bytes[start] = uint8_t(length);
	bytes[start + 1] = uint8_t(length >> 8);
}

void string_entry(std::vector<uint8_t> &bytes, std::u16string_view key, std::u16string_view value)
{
	const auto start = begin_block(bytes, key, uint16_t(value.size() + 1), 1);
	for (const auto character : value)
		put16(bytes, character);
	put16(bytes, 0);
	end_block(bytes, start);
}

constexpr uint32_t page = 0x1000, file_unit = 0x200, stub_size = 16;

uint32_t rounded(uint32_t value, uint32_t unit)
{
	return (value + unit - 1) & ~(unit - 1);
}

struct Section {
	std::string_view name;
	std::vector<uint8_t> bytes;
	uint32_t flags, address = 0, offset = 0;
};

// The functions of a library by number, those published under a fixed one at theirs and the others after them.
std::map<uint32_t, std::string_view> numbered_exports(std::string_view library)
{
	std::map<uint32_t, std::string_view> numbered;
	std::map<std::string_view, uint32_t> fixed;
	for (const auto &[name, ordinal] : system_export_ordinals(library))
		if (ordinal && !numbered.contains(ordinal) && !fixed.contains(name)) {
			numbered.emplace(ordinal, name);
			fixed.emplace(name, ordinal);
		}
	uint32_t next = numbered.empty() ? 1 : numbered.rbegin()->first + 1;
	for (const auto name : system_export_names(library))
		if (fixed.emplace(name, next).second)
			numbered.emplace(next++, name);
	return numbered;
}

std::vector<uint8_t> export_table(std::string_view library, const std::map<uint32_t, std::string_view> &numbered, uint32_t address, uint32_t code)
{
	const uint32_t first = numbered.begin()->first, places = numbered.rbegin()->first - first + 1;
	std::map<std::string_view, uint32_t> names;
	for (const auto &[ordinal, name] : numbered)
		names.emplace(name, ordinal - first);
	const uint32_t functions = 40, name_list = functions + places * 4, number_list = name_list + uint32_t(names.size()) * 4,
		text = number_list + uint32_t(names.size()) * 2;
	std::vector<uint8_t> table;
	put32(table, 0);
	put32(table, 0);
	put32(table, 0);
	put32(table, address + text);
	put32(table, first);
	put32(table, places);
	put32(table, uint32_t(names.size()));
	put32(table, address + functions);
	put32(table, address + name_list);
	put32(table, address + number_list);
	uint32_t stub = code;
	for (uint32_t place = 0; place < places; ++place) {
		const bool taken = numbered.contains(first + place);
		put32(table, taken ? stub : 0);
		stub += taken ? stub_size : 0;
	}
	uint32_t at = address + text + uint32_t(library.size()) + 1;
	for (const auto &[name, place] : names) {
		put32(table, at);
		at += uint32_t(name.size()) + 1;
	}
	for (const auto &[name, place] : names)
		put16(table, uint16_t(place));
	const auto write = [&](std::string_view value) {
		table.insert(table.end(), value.begin(), value.end());
		table.push_back(0);
	};
	write(library);
	for (const auto &[name, place] : names)
		write(name);
	return table;
}

// The version as resource 1 of its type, in English.
std::vector<uint8_t> resource_table(std::string_view library, uint32_t address)
{
	const auto version = system_version(widen_ascii(std::string(library)));
	std::vector<uint8_t> table;
	const auto directory = [&](uint32_t id, uint32_t target) {
		put32(table, 0);
		put32(table, 0);
		put32(table, 0);
		put16(table, 0);
		put16(table, 1);
		put32(table, id);
		put32(table, target);
	};
	directory(16, 0x80000000 | 24);
	directory(1, 0x80000000 | 48);
	directory(0x409, 72);
	put32(table, address + 88);
	put32(table, uint32_t(version.size()));
	put32(table, 0);
	put32(table, 0);
	table.insert(table.end(), version.begin(), version.end());
	return table;
}

}

// Version resource that Windows system libraries carry; the numbers describe Windows 10 build 19041.
std::vector<uint8_t> system_version(std::u16string_view name)
{
	std::vector<uint8_t> bytes;
	const auto root = begin_block(bytes, u"VS_VERSION_INFO", 52, 0);
	put32(bytes, 0xfeef04bd);
	put32(bytes, 0x10000);
	put32(bytes, 10U << 16);
	put32(bytes, (19041U << 16) | 1);
	put32(bytes, 10U << 16);
	put32(bytes, (19041U << 16) | 1);
	put32(bytes, 0x3f);
	put32(bytes, 0);
	put32(bytes, 0x40004);
	put32(bytes, name.ends_with(u".exe") ? 1 : 2);
	put32(bytes, 0);
	put32(bytes, 0);
	put32(bytes, 0);
	const auto strings = begin_block(bytes, u"StringFileInfo", 0, 1);
	const auto table = begin_block(bytes, u"040904b0", 0, 1);
	string_entry(bytes, u"CompanyName", u"Microsoft Corporation");
	string_entry(bytes, u"FileDescription", name);
	string_entry(bytes, u"FileVersion", u"10.0.19041.1 (WinBuild.160101.0800)");
	string_entry(bytes, u"InternalName", name);
	string_entry(bytes, u"OriginalFilename", name);
	string_entry(bytes, u"ProductName", u"Microsoft® Windows® Operating System");
	string_entry(bytes, u"ProductVersion", u"10.0.19041.1");
	end_block(bytes, table);
	end_block(bytes, strings);
	const auto variables = begin_block(bytes, u"VarFileInfo", 0, 1);
	const auto translation = begin_block(bytes, u"Translation", 4, 0);
	put16(bytes, 0x0409);
	put16(bytes, 0x04b0);
	end_block(bytes, translation);
	end_block(bytes, variables);
	end_block(bytes, root);
	return bytes;
}

std::vector<uint8_t> system_file(std::string_view library, bool is_64)
{
	const auto numbered = numbered_exports(library);
	std::vector<Section> sections;
	std::vector<uint8_t> code;
	for (const auto &[ordinal, name] : numbered) {
		// xor eax, eax and a return, which on x86 takes the arguments away.
		const uint32_t words = is_64 ? 0 : system_export_words(library, name);
		std::vector<uint8_t> stub{0x31, 0xc0};
		if (words && words != UINT32_MAX) {
			stub.push_back(0xc2);
			put16(stub, uint16_t(words * 4));
		} else {
			stub.push_back(0xc3);
		}
		stub.resize(stub_size, 0xcc);
		code.insert(code.end(), stub.begin(), stub.end());
	}
	if (code.empty())
		code.push_back(0xc3);
	uint32_t address = page;
	const auto add = [&](std::string_view name, std::vector<uint8_t> bytes, uint32_t flags) {
		sections.push_back({name, std::move(bytes), flags, address});
		address += rounded(uint32_t(sections.back().bytes.size()), page);
	};
	add(".text", std::move(code), 0x60000020);
	const uint32_t exports_at = address;
	if (!numbered.empty())
		add(".rdata", export_table(library, numbered, address, page), 0x40000040);
	const uint32_t exports_size = numbered.empty() ? 0 : uint32_t(sections.back().bytes.size()), resources_at = address;
	add(".rsrc", resource_table(library, address), 0x40000040);
	const uint32_t resources_size = uint32_t(sections.back().bytes.size());

	std::vector<uint8_t> file(64, 0);
	file[0] = 'M';
	file[1] = 'Z';
	file[0x18] = 0x40;
	file[0x3c] = 64;
	put32(file, 0x4550);
	put16(file, is_64 ? 0x8664 : 0x14c);
	put16(file, uint16_t(sections.size()));
	put32(file, 0x5e000000);
	put32(file, 0);
	put32(file, 0);
	put16(file, is_64 ? 240 : 224);
	put16(file, is_64 ? 0x2022 : 0x2102);
	const auto put_size = [&](uint64_t value) {
		put32(file, uint32_t(value));
		if (is_64)
			put32(file, uint32_t(value >> 32));
	};
	const uint32_t headers = rounded(uint32_t(file.size() + (is_64 ? 240 : 224) + sections.size() * 40), file_unit);
	uint32_t offset = headers, code_size = 0, data_size = 0;
	for (auto &section : sections) {
		section.offset = offset;
		const uint32_t size = rounded(uint32_t(section.bytes.size()), file_unit);
		offset += size;
		(section.flags & 0x20 ? code_size : data_size) += size;
	}
	put16(file, is_64 ? 0x20b : 0x10b);
	put16(file, 14);
	put32(file, code_size);
	put32(file, data_size);
	put32(file, 0);
	put32(file, 0);
	put32(file, page);
	if (!is_64)
		put32(file, exports_at);
	put_size(is_64 ? 0x180000000ULL : 0x10000000ULL);
	put32(file, page);
	put32(file, file_unit);
	for (const uint16_t version : {10, 0, 10, 0, 10, 0})
		put16(file, version);
	put32(file, 0);
	put32(file, address);
	put32(file, headers);
	put32(file, 0);
	put16(file, 2);
	put16(file, 0x140);
	put_size(0x40000);
	put_size(0x1000);
	put_size(0x100000);
	put_size(0x1000);
	put32(file, 0);
	put32(file, 16);
	put32(file, exports_size ? exports_at : 0);
	put32(file, exports_size);
	put32(file, 0);
	put32(file, 0);
	put32(file, resources_at);
	put32(file, resources_size);
	for (int directory = 3; directory < 16; ++directory) {
		put32(file, 0);
		put32(file, 0);
	}
	for (const auto &section : sections) {
		std::string name(section.name);
		name.resize(8, 0);
		file.insert(file.end(), name.begin(), name.end());
		put32(file, uint32_t(section.bytes.size()));
		put32(file, section.address);
		put32(file, rounded(uint32_t(section.bytes.size()), file_unit));
		put32(file, section.offset);
		put32(file, 0);
		put32(file, 0);
		put32(file, 0);
		put32(file, section.flags);
	}
	for (const auto &section : sections) {
		file.resize(section.offset, 0);
		file.insert(file.end(), section.bytes.begin(), section.bytes.end());
	}
	file.resize(offset, 0);
	return file;
}

void place_system_files(const std::filesystem::path &root)
{
	// Raised when what is written changes; the files written before stay as they are.
	constexpr std::string_view edition = "2";
	const auto mark = root / "system-files";
	std::error_code error;
	if (std::ifstream written(mark); written) {
		std::string text;
		written >> text;
		if (text == edition)
			return;
	}
	for (const auto &[folder, is_64] : {std::pair{"system32", true}, std::pair{"syswow64", false}})
		for (const auto library : system_library_names()) {
			const auto path = root / "drive_c" / "windows" / folder / library;
			if (std::filesystem::exists(std::filesystem::symlink_status(path, error)))
				continue;
			const auto bytes = system_file(library, is_64);
			// Another process of the prefix may write the same file: each writes its own and the last one named stays.
			auto temporary = path;
			temporary += "." + std::to_string(::getpid());
			if (std::ofstream out(temporary, std::ios::binary); !out.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size())))
				continue;
			std::filesystem::rename(temporary, path, error);
		}
	// The settings files every Windows has, which old programs look for and add to.
	for (const auto &[name, text] : {std::pair{"win.ini", "; for 16-bit app support\r\n[fonts]\r\n[extensions]\r\n[mci extensions]\r\n[files]\r\n"},
			std::pair{"system.ini", "; for 16-bit app support\r\n[386Enh]\r\n[drivers]\r\n[mci]\r\n"}})
		if (const auto path = root / "drive_c" / "windows" / name; !std::filesystem::exists(std::filesystem::symlink_status(path, error)))
			std::ofstream(path, std::ios::binary) << text;
	std::ofstream(mark) << edition << '\n';
}

}
