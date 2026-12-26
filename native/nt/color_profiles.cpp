// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.
#include "kernel_context.h"
#include "text.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

// The colour profiles of the system for mscms.dll: the folder they are installed to, and the one that describes sRGB.

namespace raven {

namespace {

constexpr uint32_t error_file_not_found = 2, error_not_supported = 50, error_invalid_parameter = 87, error_insufficient_buffer = 122;
constexpr std::u16string_view color_folder = u"C:\\Windows\\System32\\spool\\drivers\\color", standard_name = u"sRGB Color Space Profile.icm";
constexpr size_t header_size = 128;

// An ICC profile being written: numbers are big-endian, and the parts begin at multiples of four.
class ProfileWriter {
public:
	void number(uint32_t value, size_t size = 4)
	{
		for (size_t shift = size; shift--;)
			bytes.push_back(uint8_t(value >> (8 * shift)));
	}
	void mark(std::string_view text) { bytes.insert(bytes.end(), text.begin(), text.end()); }
	void fixed(double value) { number(uint32_t(int32_t(std::lround(value * 65536)))); }
	void align() { bytes.resize((bytes.size() + 3) / 4 * 4); }
	void patch(size_t at, uint32_t value)
	{
		for (size_t index = 0; index < 4; ++index)
			bytes[at + index] = uint8_t(value >> (24 - 8 * index));
	}
	std::vector<uint8_t> bytes;
};
