// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.
#include "process_details.h"

#include "paths.h"

#include <algorithm>
#include <cstring>
#include <ctime>
#include <fstream>
#include <map>
#include <random>
#include <sys/resource.h>
#include <unistd.h>

namespace raven {

namespace {

constexpr uint32_t quota_limits = 1, io_counters = 2, memory_counters = 3, process_times = 4, hard_error_mode = 12, priority_class = 18, priority_boost = 22,
	device_map = 23, session = 24, device_maps_apart = 28, debug_flags = 31, io_priority = 33, cookie = 36, image_information = 37, cycle_time = 38,
	page_priority = 39, protection = 61, subsystem = 75;
constexpr uint32_t image_name = 27, image_path = 43, command_line = 60;

// The fields of a structure, one after another, each at a multiple of its own size as a compiler places them.
class Fields {
public:
	void put(uint64_t value, size_t size)
	{
		bytes.resize((bytes.size() + size - 1) / size * size + size);
		std::memcpy(bytes.data() + bytes.size() - size, &value, size);
	}
	std::vector<uint8_t> bytes;
};

std::map<std::string, uint64_t> numbers_of(const char *file)
{
	std::ifstream source(file);
	std::map<std::string, uint64_t> found;
	for (std::string line; std::getline(source, line);) {
		const auto colon = line.find(':');
		if (colon != line.npos)
			found[line.substr(0, colon)] = std::strtoull(line.c_str() + colon + 1, nullptr, 10);
	}
	return found;
}

uint64_t hundreds_of_nanoseconds(const timeval &time)
{
	return uint64_t(time.tv_sec) * 10000000 + uint64_t(time.tv_usec) * 10;
}

// The moment the process began: how long it has run, by the ticks the kernel counts, before now.
uint64_t created()
{
	std::ifstream stat("/proc/self/stat");
	std::string text;
	std::getline(stat, text);
	const auto name_end = text.rfind(')');
	uint64_t ticks = 0;
	if (name_end != text.npos) {
		const char *at = text.c_str() + name_end + 1;
		// The state and the numbers up to the twenty-second field.
		for (int field = 3; field <= 22 && *at; ++field) {
			at += std::strspn(at, " ");
			if (field == 22)
				ticks = std::strtoull(at, nullptr, 10);
			at += std::strcspn(at, " ");
		}
	}
	timespec now{}, up{};
	clock_gettime(CLOCK_REALTIME, &now);
	clock_gettime(CLOCK_BOOTTIME, &up);
	const auto units = [](const timespec &time) { return uint64_t(time.tv_sec) * 10000000 + uint64_t(time.tv_nsec) / 100; };
	const uint64_t began = ticks * 10000000 / uint64_t(std::max<long>(1, ::sysconf(_SC_CLK_TCK)));
	return units(now) + 116444736000000000ULL - (units(up) - std::min(units(up), began));
}
