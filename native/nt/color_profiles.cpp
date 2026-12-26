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

// The profile of a screen with the primaries and the curve of IEC 61966-2-1, adapted to the white of the connection space.
std::vector<uint8_t> standard_profile()
{
	struct Point { const char *tag; double x, y, z; };
	static constexpr Point points[] = {{"wtpt", 0.95045, 1, 1.08905}, {"rXYZ", 0.4360747, 0.2225045, 0.0139322},
		{"gXYZ", 0.3850649, 0.7168786, 0.0971045}, {"bXYZ", 0.1430804, 0.0606169, 0.7141733}};
	static constexpr std::string_view curves[] = {"rTRC", "gTRC", "bTRC"}, description = "sRGB IEC61966-2.1", rights = "No copyright, use freely";
	constexpr size_t count = std::size(points) + std::size(curves) + 2, entry = 12, steps = 1024;
	ProfileWriter out;
	out.number(0);
	out.number(0);
	out.number(0x02100000);
	out.mark("mntrRGB XYZ ");
	for (const uint32_t part : {2026, 1, 1, 0, 0, 0})
		out.number(part, 2);
	out.mark("acspMSFT");
	out.bytes.resize(68);
	for (const double part : {0.9642, 1.0, 0.8249})
		out.fixed(part);
	out.bytes.resize(header_size);
	out.number(count);
	size_t place = out.bytes.size();
	out.bytes.resize(place + count * entry);
	const auto begin = [&](std::string_view tag) {
		out.align();
		std::memcpy(out.bytes.data() + place, tag.data(), 4);
		out.patch(place + 4, uint32_t(out.bytes.size()));
	};
	const auto end = [&](size_t start) {
		out.patch(place + 8, uint32_t(out.bytes.size() - start));
		place += entry;
	};
	begin("desc");
	size_t start = out.bytes.size();
	out.mark("desc");
	out.number(0);
	out.number(uint32_t(description.size() + 1));
	out.mark(description);
	// The terminator, and the empty forms of the description in Unicode and for the Macintosh.
	out.bytes.resize(out.bytes.size() + 1 + 8 + 3 + 67);
	end(start);
	begin("cprt");
	start = out.bytes.size();
	out.mark("text");
	out.number(0);
	out.mark(rights);
	out.number(0, 1);
	end(start);
	for (const auto &point : points) {
		begin(point.tag);
		start = out.bytes.size();
		out.mark("XYZ ");
		out.number(0);
		for (const double part : {point.x, point.y, point.z})
			out.fixed(part);
		end(start);
	}
	// The three curves are one piece of data.
	out.align();
	start = out.bytes.size();
	out.mark("curv");
	out.number(0);
	out.number(steps);
	for (size_t step = 0; step < steps; ++step) {
		const double value = double(step) / (steps - 1);
		out.number(uint32_t(std::lround(65535 * (value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4)))), 2);
	}
	for (const auto tag : curves) {
		std::memcpy(out.bytes.data() + place, tag.data(), 4);
		out.patch(place + 4, uint32_t(start));
		end(start);
	}
	out.patch(0, uint32_t(out.bytes.size()));
	return out.bytes;
}

class ColorProfiles {
public:
	ColorProfiles(KernelContext &context, bool wide) : context(context), wide(wide) {}

	void directory(ApiCall &call) const
	{
		if (call[0] || !call[2]) {
			call.fail(error_invalid_parameter);
			return;
		}
		(void)folder();
		give(call, 1, 2, std::u16string(color_folder));
	}
	// GetStandardColorSpaceProfile(machine, space, name, size)
	void standard(ApiCall &call) const
	{
		constexpr uint32_t srgb = 0x73524742, windows_space = 0x57696e20;
		if (!here(call))
			return;
		if (!call[3]) {
			call.fail(error_invalid_parameter);
			return;
		}
		if (call.u32(1) != srgb && call.u32(1) != windows_space) {
			call.fail(error_file_not_found);
			return;
		}
		(void)folder();
		give(call, 2, 3, std::u16string(color_folder) + u'\\' + std::u16string(standard_name));
	}
	// EnumColorProfiles(machine, wanted, names, size, count): the names one after the other, with an empty one at the end.
	void list(ApiCall &call) const
	{
		if (!here(call))
			return;
		if (!call[1] || !call[3]) {
			call.fail(error_invalid_parameter);
			return;
		}
		std::vector<std::u16string> names;
		std::error_code error;
		for (const auto &file : std::filesystem::directory_iterator(folder(), error))
			if (file.is_regular_file(error) && is_wanted(call, file.path()))
				names.push_back(from_utf8(file.path().filename().string()));
		std::sort(names.begin(), names.end());
		std::vector<uint8_t> bytes;
		for (const auto &name : names)
			append(bytes, name);
		append(bytes, u"");
		const uint32_t capacity = call.load<uint32_t>(call[3]);
		call.store<uint32_t>(call[3], uint32_t(bytes.size()));
		if (call[4])
			call.store<uint32_t>(call[4], uint32_t(names.size()));
		if (!call[2] || capacity < bytes.size()) {
			call.fail(error_insufficient_buffer);
			return;
		}
		call.write(call[2], bytes);
		call.ret(1);
	}
	void install(ApiCall &call) const
	{
		const auto name = named(call);
		if (!name)
			return;
		const auto from = context.paths.resolve(*name);
		std::error_code error;
		if (!from || !from->exists || !std::filesystem::is_regular_file(from->host, error)) {
			call.fail(error_file_not_found);
			return;
		}
		const auto target = folder() / to_utf8(last_part(*name));
		if (!std::filesystem::equivalent(from->host, target, error))
			std::filesystem::copy_file(from->host, target, std::filesystem::copy_options::overwrite_existing, error);
		if (error && !std::filesystem::exists(target))
			call.fail(5);
		else
			call.ret(1);
	}
	// UninstallColorProfile(machine, name, delete): what is in the folder is installed, so a profile is taken away with its file.
	void uninstall(ApiCall &call) const
	{
		const auto name = named(call);
		if (!name)
			return;
		const auto found = context.paths.resolve(std::u16string(color_folder) + u'\\' + last_part(*name));
		if (!found || !found->exists) {
			call.fail(error_file_not_found);
			return;
		}
		std::error_code error;
		if (call.u32(2))
			std::filesystem::remove(found->host, error);
		if (error)
			call.fail(5);
		else
			call.ret(1);
