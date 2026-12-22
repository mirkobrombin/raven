#include "host_statistics.h"
#include "kernel_context.h"
#include "text.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <map>
#include <thread>

// Performance counters (pdh.dll): the objects, instances and counters programs ask for most, over what the host counts.

namespace raven {

namespace {

constexpr uint32_t no_machine = 0x800007d0, no_instance = 0x800007d1, more_data = 0x800007d2, no_data = 0x800007d5, no_object = 0xc0000bb8,
	no_counter = 0xc0000bb9, invalid_handle = 0xc0000bbc, invalid_argument = 0xc0000bbd, function_not_found = 0xc0000bbe, invalid_path = 0xc0000bc4,
	invalid_data = 0xc0000bc6, string_not_found = 0xc0000bd4;

uint64_t serve(const ApiRegistry &registry, ApiCall &call, std::string_view name, std::vector<uint64_t> arguments)
{
	auto inner = call.with(std::move(arguments));
	registry.find(name)->second(inner);
	return inner.result;
}

// How a counter's value comes from what is counted: as it is, by the second, or as a share of a base in percent, over the time between two
// collections or at the last one.
enum class Kind { value, rate, share, portion };

struct Sample {
	uint64_t value = 0, base = 0;
};
using Samples = std::map<std::u16string, Sample>;

struct CounterInfo {
	const char16_t *object, *name;
	uint32_t object_index, index;
	Kind kind;
	uint32_t type() const
	{
		constexpr uint32_t large_count = 0x00010100, bulk_rate = 0x10410500, timer = 0x20510500, fraction = 0x20020400;
		return kind == Kind::value ? large_count : kind == Kind::rate ? bulk_rate : kind == Kind::share ? timer : fraction;
	}
};

// Numbers are those of the English names in every Windows; 0 where a counter came later and has none that stays the same.
constexpr CounterInfo counters[] = {
	{u"Processor", u"% Processor Time", 238, 6, Kind::share}, {u"Processor", u"% User Time", 238, 142, Kind::share},
	{u"Processor", u"% Privileged Time", 238, 144, Kind::share}, {u"Processor", u"% Interrupt Time", 238, 698, Kind::share},
	{u"Processor", u"% Idle Time", 238, 1746, Kind::share},
	{u"Processor Information", u"% Processor Time", 0, 6, Kind::share}, {u"Processor Information", u"% User Time", 0, 142, Kind::share},
	{u"Processor Information", u"% Privileged Time", 0, 144, Kind::share}, {u"Processor Information", u"% Interrupt Time", 0, 698, Kind::share},
	{u"Processor Information", u"% Idle Time", 0, 1746, Kind::share}, {u"Processor Information", u"% Processor Utility", 0, 0, Kind::share},
	{u"Memory", u"Available Bytes", 4, 24, Kind::value}, {u"Memory", u"Available KBytes", 4, 1380, Kind::value},
	{u"Memory", u"Available MBytes", 4, 1382, Kind::value}, {u"Memory", u"Committed Bytes", 4, 26, Kind::value},
	{u"Memory", u"Commit Limit", 4, 30, Kind::value}, {u"Memory", u"% Committed Bytes In Use", 4, 1406, Kind::portion},
	{u"Memory", u"Cache Bytes", 4, 818, Kind::value},
	{u"System", u"System Up Time", 2, 674, Kind::value}, {u"System", u"Context Switches/sec", 2, 146, Kind::rate},
	{u"System", u"Processor Queue Length", 2, 44, Kind::value}, {u"System", u"Processes", 2, 248, Kind::value},
	{u"System", u"Threads", 2, 250, Kind::value},
	{u"PhysicalDisk", u"% Disk Time", 234, 200, Kind::share}, {u"PhysicalDisk", u"% Idle Time", 234, 1482, Kind::share},
	{u"PhysicalDisk", u"Current Disk Queue Length", 234, 198, Kind::value}, {u"PhysicalDisk", u"Disk Transfers/sec", 234, 212, Kind::rate},
	{u"PhysicalDisk", u"Disk Reads/sec", 234, 214, Kind::rate}, {u"PhysicalDisk", u"Disk Writes/sec", 234, 216, Kind::rate},
	{u"PhysicalDisk", u"Disk Bytes/sec", 234, 218, Kind::rate}, {u"PhysicalDisk", u"Disk Read Bytes/sec", 234, 220, Kind::rate},
	{u"PhysicalDisk", u"Disk Write Bytes/sec", 234, 222, Kind::rate},
	{u"Network Interface", u"Bytes Total/sec", 510, 388, Kind::rate}, {u"Network Interface", u"Bytes Received/sec", 510, 264, Kind::rate},
	{u"Network Interface", u"Bytes Sent/sec", 510, 506, Kind::rate}, {u"Network Interface", u"Packets Received/sec", 510, 266, Kind::rate},
	{u"Network Interface", u"Packets Sent/sec", 510, 452, Kind::rate},
	{u"Process", u"% Processor Time", 230, 6, Kind::share}, {u"Process", u"% User Time", 230, 142, Kind::share},
	{u"Process", u"% Privileged Time", 230, 144, Kind::share}, {u"Process", u"Working Set", 230, 180, Kind::value},
	{u"Process", u"Private Bytes", 230, 186, Kind::value}, {u"Process", u"Page File Bytes", 230, 184, Kind::value},
	{u"Process", u"Thread Count", 230, 680, Kind::value}, {u"Process", u"ID Process", 230, 784, Kind::value}};

std::u16string digits(uint64_t value)
{
	const auto text = std::to_string(value);
	return {text.begin(), text.end()};
}

uint64_t elapsed()
{
	return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count()) / 100;
}

// One program Toolhelp lists, under its name without the extension.
struct ProgramEntry {
	std::u16string name;
	uint32_t id = 0, threads = 0;
};
