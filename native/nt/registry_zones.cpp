// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.
#include "registry.h"
#include "time_zones.h"

#include <cstring>

namespace raven {

namespace {

constexpr std::u16string_view zones_key = u"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Time Zones";
constexpr std::u16string_view clock_key = u"HKEY_LOCAL_MACHINE\\SYSTEM\\CurrentControlSet\\Control\\TimeZoneInformation";

std::u16string capitals(std::u16string_view text)
{
	std::u16string result(text);
	for (auto &character : result)
		if (character >= u'a' && character <= u'z')
			character = char16_t(character - (u'a' - u'A'));
	return result;
}

template<class T>
std::vector<uint8_t> bytes_of(const T &value)
{
	std::vector<uint8_t> bytes(sizeof value);
	std::memcpy(bytes.data(), &value, sizeof value);
	return bytes;
}

std::vector<uint8_t> text_bytes(std::u16string_view text)
{
	std::vector<uint8_t> bytes(text.size() * 2 + 2);
	std::memcpy(bytes.data(), text.data(), text.size() * 2);
	return bytes;
}

}

void NativeRegistry::show_time_zones(std::u16string_view folded)
{
	if (zones_shown || seeding)
		return;
	static const std::u16string zones_folded = capitals(zones_key), clock_folded = capitals(clock_key);
	if (!folded.starts_with(zones_folded) && !folded.starts_with(clock_folded))
		return;
	zones_shown = true;
	add_time_zones();
}
