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
		uint32_t count = 0;
		const auto bytes = wanted_names(call, count);
		const uint32_t capacity = call.load<uint32_t>(call[3]);
		call.store<uint32_t>(call[3], uint32_t(bytes.size()));
		if (call[4])
			call.store<uint32_t>(call[4], count);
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
	}

	// The Wcs functions name whose profiles they mean first; those of the system are every user's here.
	// WcsEnumColorProfilesSize(scope, wanted, size)
	void size_of_list(ApiCall &call) const
	{
		if (!is_scope(call.u32(0)) || !call[1] || !call[2]) {
			call.fail(error_invalid_parameter);
			return;
		}
		uint32_t count = 0;
		call.store<uint32_t>(call[2], uint32_t(wanted_names(call, count).size()));
		call.ret(1);
	}
	// WcsEnumColorProfiles(scope, wanted, names, size, count)
	void list_into(ApiCall &call) const
	{
		if (!is_scope(call.u32(0)) || !call[1] || !call[2]) {
			call.fail(error_invalid_parameter);
			return;
		}
		uint32_t count = 0;
		const auto bytes = wanted_names(call, count);
		if (call[4])
			call.store<uint32_t>(call[4], count);
		if (call.u32(3) < bytes.size()) {
			call.fail(error_insufficient_buffer);
			return;
		}
		call.write(call[2], bytes);
		call.ret(1);
	}
	// WcsGetDefaultColorProfileSize(scope, device, type, subtype, id, size) and WcsGetDefaultColorProfile(scope, device, type, subtype, id,
	// size, name): no device has a profile of its own, so the default is the standard one, an ICC profile.
	void default_name(ApiCall &call, bool only_size) const
	{
		constexpr uint32_t icc = 0, last_type = 3;
		const uint64_t target = only_size ? call[5] : call[6];
		if (!is_scope(call.u32(0)) || call.u32(2) > last_type || !target) {
			call.fail(error_invalid_parameter);
			return;
		}
		if (call.u32(2) != icc) {
			call.fail(error_file_not_found);
			return;
		}
		(void)folder();
		std::vector<uint8_t> bytes;
		append(bytes, std::u16string(standard_name));
		if (only_size) {
			call.store<uint32_t>(target, uint32_t(bytes.size()));
		} else if (call.u32(5) < bytes.size()) {
			call.fail(error_insufficient_buffer);
			return;
		} else {
			call.write(target, bytes);
		}
		call.ret(1);
	}

private:
	// WCS_PROFILE_MANAGEMENT_SCOPE: the system's, the current user's.
	static bool is_scope(uint32_t scope) { return scope <= 1; }
	// The names of the profiles call[1] asks for, one after the other with an empty one at the end.
	std::vector<uint8_t> wanted_names(ApiCall &call, uint32_t &count) const
	{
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
		count = uint32_t(names.size());
		return bytes;
	}
	// Only the profiles of this machine are served.
	bool here(ApiCall &call) const
	{
		if (call[0])
			call.fail(error_not_supported);
		return !call[0];
	}
	std::optional<std::u16string> named(ApiCall &call) const
	{
		if (!here(call))
			return std::nullopt;
		if (!call[1]) {
			call.fail(error_invalid_parameter);
			return std::nullopt;
		}
		return wide ? call.wide(call[1], 260) : from_ansi(call.narrow(call[1], 260), system_ansi_page());
	}
	static std::u16string last_part(const std::u16string &name)
	{
		const auto slash = name.find_last_of(u"\\/:");
		return slash == name.npos ? name : name.substr(slash + 1);
	}
	// The folder is made, with the standard profile in it, when it is first asked for.
	std::filesystem::path folder() const
	{
		const auto resolved = context.paths.resolve(std::u16string(color_folder));
		if (!resolved)
			return {};
		std::error_code error;
		std::filesystem::create_directories(resolved->host, error);
		const std::filesystem::path path = resolved->host, file = path / to_utf8(std::u16string(standard_name));
		if (!std::filesystem::exists(file, error)) {
			const auto bytes = standard_profile();
			std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
		}
		return path;
	}
	void append(std::vector<uint8_t> &bytes, const std::u16string &text) const
	{
		if (wide) {
			const auto *data = reinterpret_cast<const uint8_t *>(text.c_str());
			bytes.insert(bytes.end(), data, data + (text.size() + 1) * 2);
		} else {
			const auto narrow = to_ansi(text, system_ansi_page());
			bytes.insert(bytes.end(), narrow.c_str(), narrow.c_str() + narrow.size() + 1);
		}
	}
	// The size is in bytes with the terminator; a buffer that is missing or short learns the size it needs.
	void give(ApiCall &call, size_t buffer, size_t size, const std::u16string &text) const
	{
		std::vector<uint8_t> bytes;
		append(bytes, text);
		const uint32_t capacity = call.load<uint32_t>(call[size]);
		call.store<uint32_t>(call[size], uint32_t(bytes.size()));
		if (!call[buffer] || capacity < bytes.size()) {
			call.fail(error_insufficient_buffer);
			return;
		}
		call.write(call[buffer], bytes);
		call.ret(1);
	}
	// Whether a file is a profile with what ENUMTYPE asks for: each field that counts has a bit, and stands at a place of the header.
	bool is_wanted(ApiCall &call, const std::filesystem::path &path) const
	{
		struct Field { uint32_t bit; size_t header, words, wanted; };
		// Places count from the field after the device's name. The class of a device has the mark of the profiles made for it.
		static constexpr Field fields[] = {{0x10, 4, 1, 16}, {0x20, 12, 1, 20}, {0x40, 16, 1, 24}, {0x80, 20, 1, 28}, {0x100, 36, 1, 32},
			{0x200, 40, 1, 36}, {0x400, 44, 1, 40}, {0x800, 48, 1, 44}, {0x1000, 52, 1, 48}, {0x2000, 56, 2, 52}, {0x4000, 64, 1, 60},
			{0x8000, 80, 1, 64}, {0x10000, 12, 1, 68}};
		constexpr uint32_t of_devices = 0xf;
		std::array<uint8_t, header_size> header{};
		std::ifstream file(path, std::ios::binary);
		if (!file.read(reinterpret_cast<char *>(header.data()), std::streamsize(header.size())) || std::memcmp(header.data() + 36, "acsp", 4))
			return false;
		// No device has a profile of its own here.
		const uint32_t asked = call.load<uint32_t>(call[1] + 8);
		if (asked & of_devices)
			return false;
		const uint64_t after_name = call[1] + (call.pointer_width() == 8 ? 24 : 16);
		for (const auto &field : fields)
			for (size_t word = 0; asked & field.bit && word < field.words; ++word) {
				uint32_t value = 0;
				for (size_t byte = 0; byte < 4; ++byte)
					value = value << 8 | header[field.header + 4 * word + byte];
				if (value != call.load<uint32_t>(after_name + field.wanted + 4 * word))
					return false;
			}
		return true;
	}

	KernelContext &context;
	const bool wide;
};

}

void register_color_profile_api(ApiRegistry &registry, KernelContext &context)
{
	for (const bool wide : {true, false}) {
		const ColorProfiles profiles(context, wide);
		const std::string letter = wide ? "W" : "A";
		registry.add("GetColorDirectory" + letter, 3, [profiles](ApiCall &call) { profiles.directory(call); });
		registry.add("GetStandardColorSpaceProfile" + letter, 4, [profiles](ApiCall &call) { profiles.standard(call); });
		registry.add("EnumColorProfiles" + letter, 5, [profiles](ApiCall &call) { profiles.list(call); });
		registry.add("InstallColorProfile" + letter, 2, [profiles](ApiCall &call) { profiles.install(call); });
		registry.add("UninstallColorProfile" + letter, 3, [profiles](ApiCall &call) { profiles.uninstall(call); });
	}
	const ColorProfiles profiles(context, true);
	registry.add("WcsEnumColorProfilesSize", 3, [profiles](ApiCall &call) { profiles.size_of_list(call); });
	registry.add("WcsEnumColorProfiles", 5, [profiles](ApiCall &call) { profiles.list_into(call); });
	registry.add("WcsGetDefaultColorProfileSize", 6, [profiles](ApiCall &call) { profiles.default_name(call, true); });
	registry.add("WcsGetDefaultColorProfile", 7, [profiles](ApiCall &call) { profiles.default_name(call, false); });
	// WcsGetDefaultRenderingIntent(scope, intent): perceptual until somebody chooses another, which nothing here does.
	registry.add("WcsGetDefaultRenderingIntent", 2, [](ApiCall &call) {
		constexpr uint32_t last_scope = 1, perceptual = 0;
		if (call.u32(0) > last_scope || !call[1]) {
			call.fail(error_invalid_parameter);
			return;
		}
		call.store<uint32_t>(call[1], perceptual);
		call.ret(1);
	});
	// WcsGetUsePerUserProfiles(device, class, answer): every device takes the system's profiles until its user chooses others.
	registry.add("WcsGetUsePerUserProfiles", 3, [](ApiCall &call) {
		constexpr uint32_t monitor = 0x6d6e7472, printer = 0x70727472, scanner = 0x73636e72;
		const uint32_t kind = call.u32(1);
		if (!call[0] || !call[2] || (kind != monitor && kind != printer && kind != scanner)) {
			call.fail(error_invalid_parameter);
			return;
		}
		call.store<uint32_t>(call[2], 0);
		call.ret(1);
	});
}

}
