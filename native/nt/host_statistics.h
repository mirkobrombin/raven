#pragma once

#include <cstdint>
#include <string>
#include <vector>

// What the host's kernel counts: the time of its processors, its memory and its disks.

namespace raven {

// Times since the host started, in units of 100 nanoseconds.
struct ProcessorTimes {
	uint64_t user = 0, system = 0, interrupt = 0, idle = 0;
	uint64_t busy() const { return user + system + interrupt; }
};
// All processors together first, then each one.
std::vector<ProcessorTimes> processor_times();

// In bytes. What is committed counts the memory and swap no longer available.
struct HostMemory {
	uint64_t total = 0, available = 0, swap = 0, swap_free = 0, cached = 0;
	uint64_t limit() const { return total + swap; }
	uint64_t left() const { return available + swap_free; }
	uint32_t load() const { return total ? uint32_t((total - available) * 100 / total) : 0; }
};
HostMemory host_memory();

// A whole disk: what was read from it and written to it, how long it was busy (in units of 100 nanoseconds) and what waits for it.
struct DiskCounters {
	std::string name;
	uint64_t reads = 0, read_bytes = 0, writes = 0, written_bytes = 0, busy = 0, waiting = 0;
};
std::vector<DiskCounters> disk_counters();

// What went through a network interface, in bytes and packets.
struct InterfaceCounters {
	std::string name;
	uint64_t received = 0, packets_received = 0, sent = 0, packets_sent = 0;
};
std::vector<InterfaceCounters> interface_counters();

// The number after a word at the start of a line of /proc/stat, such as "ctxt".
uint64_t kernel_count(const std::string &name);

}
