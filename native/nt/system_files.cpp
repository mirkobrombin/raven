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
