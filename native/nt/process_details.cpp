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

std::vector<uint8_t> memory_of(size_t width, uint64_t size)
{
	const auto status = numbers_of("/proc/self/status");
	const auto kilobytes = [&](const char *name) {
		const auto found = status.find(name);
		return (found == status.end() ? 0 : found->second) * 1024;
	};
	rusage usage{};
	getrusage(RUSAGE_SELF, &usage);
	const uint64_t own = kilobytes("RssAnon") + kilobytes("VmSwap");
	Fields fields;
	for (const uint64_t value : {kilobytes("VmPeak"), kilobytes("VmSize")})
		fields.put(value, width);
	fields.put(uint64_t(usage.ru_minflt + usage.ru_majflt), 4);
	for (const uint64_t value : {kilobytes("VmHWM"), kilobytes("VmRSS"), uint64_t(0), uint64_t(0), uint64_t(0), uint64_t(0), own, own})
		fields.put(value, width);
	// The larger structure ends in what the process has to itself.
	if (size >= fields.bytes.size() + width)
		fields.put(own, width);
	return fields.bytes;
}

// The headers of the program, as the loader read them.
std::optional<std::vector<uint8_t>> image_of(KernelContext &context, size_t width)
{
	const auto load = [&](uint64_t address, size_t size) {
		uint64_t value = 0;
		const auto bytes = context.process.read_memory(address, size);
		std::memcpy(&value, bytes.data(), std::min(size, bytes.size()));
		return value;
	};
	const uint64_t base = load(context.environment.peb() + 2 * width, width), header = base + load(base + 0x3c, 4), optional = header + 24;
	const bool wide = load(optional, 2) == 0x20b;
	const size_t word = wide ? 8 : 4;
	Fields fields;
	fields.put(base + load(optional + 16, 4), width);
	fields.put(0, 4);
	// The stack's reserve and what is committed of it at first.
	fields.put(load(optional + 72, word), width);
	fields.put(load(optional + 72 + word, word), width);
	fields.put(load(optional + 68, 2), 4);
	fields.put(load(optional + 50, 2), 2);
	fields.put(load(optional + 48, 2), 2);
	fields.put(load(optional + 40, 2), 2);
	fields.put(load(optional + 42, 2), 2);
	fields.put(load(header + 22, 2), 2);
	fields.put(load(optional + 70, 2), 2);
	fields.put(load(header + 4, 2), 2);
	fields.put(1, 1);
	fields.put(0, 1);
	fields.put(load(optional + (wide ? 104 : 88), 4), 4);
	fields.put(load(optional + 56, 4), 4);
	fields.put(load(optional + 64, 4), 4);
	return fields.bytes;
}

}

std::optional<std::vector<uint8_t>> process_details(KernelContext &context, uint32_t information, size_t width, uint64_t size)
{
	Fields fields;
	rusage usage{};
	switch (information) {
	case quota_limits:
		for (const uint64_t value : {uint64_t(UINT32_MAX), uint64_t(UINT32_MAX), uint64_t(200 * 1024), uint64_t(1380 * 1024), uint64_t(UINT32_MAX)})
			fields.put(value, width);
		fields.put(INT64_MAX, 8);
		return fields.bytes;
	case io_counters: {
		auto counts = numbers_of("/proc/self/io");
		for (const uint64_t value : {counts["syscr"], counts["syscw"], uint64_t(0), counts["rchar"], counts["wchar"], uint64_t(0)})
			fields.put(value, 8);
		return fields.bytes;
	}
	case memory_counters:
		return memory_of(width, size);
	case process_times:
		getrusage(RUSAGE_SELF, &usage);
		for (const uint64_t value : {created(), uint64_t(0), hundreds_of_nanoseconds(usage.ru_stime), hundreds_of_nanoseconds(usage.ru_utime)})
			fields.put(value, 8);
		return fields.bytes;
	case priority_class:
		// In front or not, and the normal class by its number here.
		fields.put(0, 1);
		fields.put(2, 1);
		return fields.bytes;
	case hard_error_mode:
	case priority_boost:
		fields.put(information == hard_error_mode, 4);
		return fields.bytes;
	case device_map: {
		// The drives as bits, then the kind of each.
		fields.put(0, 4);
		for (int drive = 0; drive < 32; ++drive)
			fields.put(0, 1);
		const uint32_t drives = context.paths.drives();
		for (int drive = 0; drive < 26; ++drive)
			fields.bytes[4 + drive] = drives >> drive & 1 ? 3 : 0;
		std::memcpy(fields.bytes.data(), &drives, sizeof drives);
		return fields.bytes;
	}
	case session:
	case device_maps_apart:
	case debug_flags:
		fields.put(1, 4);
		return fields.bytes;
	case io_priority:
		fields.put(2, 4);
		return fields.bytes;
	case page_priority:
		fields.put(5, 4);
		return fields.bytes;
	case cookie: {
		static const uint32_t made = std::random_device{}() | 1;
		fields.put(made, 4);
		return fields.bytes;
	}
	case image_information:
		return image_of(context, width);
	case cycle_time: {
		// At a nominal 1 GHz, as QueryProcessCycleTime counts.
		timespec spent{};
		clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &spent);
		fields.put(uint64_t(spent.tv_sec) * 1000000000 + uint64_t(spent.tv_nsec), 8);
		fields.put(0, 8);
		return fields.bytes;
	}
	case protection:
		fields.put(0, 1);
		return fields.bytes;
	case subsystem:
		fields.put(0, 4);
		return fields.bytes;
	default:
		return std::nullopt;
	}
}

std::optional<std::u16string> process_text(KernelContext &context, uint32_t information, size_t width)
{
	if (information == image_name || information == image_path) {
		const auto &path = context.launch.image_path;
		return information == image_name && path.size() > 2 && path[1] == u':' ? NativePaths::device_path(path) : path;
	}
	if (information != command_line)
		return std::nullopt;
	const auto load = [&](uint64_t address, size_t size) {
		uint64_t value = 0;
		const auto bytes = context.process.read_memory(address, size);
		std::memcpy(&value, bytes.data(), std::min(size, bytes.size()));
		return value;
	};
	const uint64_t parameters = load(context.environment.peb() + 4 * width, width), line = parameters + (width == 8 ? 0x70 : 0x40);
	const auto bytes = context.process.read_memory(load(line + width, width), load(line, 2));
	std::u16string text(bytes.size() / sizeof(char16_t), u'\0');
	std::memcpy(text.data(), bytes.data(), text.size() * sizeof(char16_t));
	return text;
}

}
