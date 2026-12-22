#include "host_statistics.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

#include <unistd.h>

namespace raven {

std::vector<ProcessorTimes> processor_times()
{
	const uint64_t tick = 10000000ULL / uint64_t(std::max(1L, ::sysconf(_SC_CLK_TCK)));
	std::vector<ProcessorTimes> times;
	std::ifstream file("/proc/stat");
	for (std::string line; std::getline(file, line) && line.starts_with("cpu");) {
		std::istringstream fields(line);
		std::string name;
		uint64_t user = 0, nice = 0, system = 0, idle = 0, waiting = 0, interrupt = 0, soft_interrupt = 0, stolen = 0;
		fields >> name >> user >> nice >> system >> idle >> waiting >> interrupt >> soft_interrupt >> stolen;
		times.push_back({(user + nice) * tick, (system + stolen) * tick, (interrupt + soft_interrupt) * tick, (idle + waiting) * tick});
	}
	if (times.empty())
		times.emplace_back();
	return times;
}

HostMemory host_memory()
{
	HostMemory memory;
	std::ifstream file("/proc/meminfo");
	std::string name, unit;
	for (uint64_t value = 0; file >> name >> value; std::getline(file, unit)) {
		if (name == "MemTotal:")
			memory.total = value * 1024;
		else if (name == "MemAvailable:")
			memory.available = value * 1024;
		else if (name == "Cached:")
			memory.cached = value * 1024;
		else if (name == "SwapTotal:")
			memory.swap = value * 1024;
		else if (name == "SwapFree:")
			memory.swap_free = value * 1024;
	}
	memory.available = std::min(memory.available, memory.total);
	return memory;
}

std::vector<DiskCounters> disk_counters()
{
	std::vector<DiskCounters> disks;
	std::ifstream file("/proc/diskstats");
	for (std::string line; std::getline(file, line);) {
		std::istringstream fields(line);
		unsigned major = 0, minor = 0;
		uint64_t merged = 0, read_sectors = 0, read_time = 0, written_sectors = 0, write_time = 0, busy = 0;
		DiskCounters disk;
		if (!(fields >> major >> minor >> disk.name >> disk.reads >> merged >> read_sectors >> read_time >> disk.writes >> merged >> written_sectors >> write_time >> disk.waiting >> busy))
			continue;
		// Partitions count what their disk counts: they end in a number, after a "p" where the disk's own name ends in one.
		const bool numbered = std::isdigit(static_cast<unsigned char>(disk.name.back()));
		const auto before = disk.name.find_last_not_of("0123456789");
		const bool whole = disk.name.starts_with("nvme") || disk.name.starts_with("mmcblk") ? before != disk.name.npos && disk.name[before] != 'p' : !numbered;
		if (!whole || disk.name.starts_with("loop") || disk.name.starts_with("ram") || disk.name.starts_with("zram") || disk.name.starts_with("dm-"))
			continue;
		disk.read_bytes = read_sectors * 512;
		disk.written_bytes = written_sectors * 512;
		disk.busy = busy * 10000;
		disks.push_back(std::move(disk));
	}
	return disks;
}

std::vector<InterfaceCounters> interface_counters()
{
	std::vector<InterfaceCounters> interfaces;
	std::ifstream file("/proc/net/dev");
	for (std::string line; std::getline(file, line);) {
		const auto colon = line.find(':');
		if (colon == line.npos)
			continue;
		InterfaceCounters entry;
		entry.name = line.substr(line.find_first_not_of(' '), colon - line.find_first_not_of(' '));
		std::istringstream fields(line.substr(colon + 1));
		uint64_t skipped = 0;
		fields >> entry.received >> entry.packets_received;
		for (int field = 0; field < 6; ++field)
			fields >> skipped;
		fields >> entry.sent >> entry.packets_sent;
		if (entry.name != "lo")
			interfaces.push_back(std::move(entry));
	}
	return interfaces;
}

uint64_t kernel_count(const std::string &name)
{
	std::ifstream file("/proc/stat");
	for (std::string line; std::getline(file, line);)
		if (line.starts_with(name + ' '))
			return std::stoull(line.substr(name.size() + 1));
	return 0;
}

}
