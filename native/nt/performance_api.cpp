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
	invalid_data = 0xc0000bc6, no_valid_value = 0xc0000bba, string_not_found = 0xc0000bd4;

uint64_t serve(const ApiRegistry &registry, ApiCall &call, std::string_view name, std::vector<uint64_t> arguments)
{
	auto inner = call.with(std::move(arguments));
	registry.handler(name)(inner);
	return inner.result;
}

// How a counter's value comes from what is counted: as it is, by the second, or as a share of a base in percent, over the time between two
// collections or at the last one. A count is a value of 32 bits, and a rest is what a share of the base leaves.
enum class Kind { value, count, rate, share, rest, portion, age };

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
		constexpr uint32_t small_count = 0x00010000, large_count = 0x00010100, bulk_rate = 0x10410500, timer = 0x20510500, inverse_timer = 0x21510500,
			fraction = 0x20020400, elapsed_time = 0x30240500;
		switch (kind) {
		case Kind::value: return large_count;
		case Kind::count: return small_count;
		case Kind::rate: return bulk_rate;
		case Kind::share: return timer;
		case Kind::rest: return inverse_timer;
		case Kind::age: return elapsed_time;
		case Kind::portion: break;
		}
		return fraction;
	}
};

// Numbers are those of the English names in every Windows; 0 where a counter came later and has none that stays the same.
constexpr CounterInfo counters[] = {
	{u"Processor", u"% Processor Time", 238, 6, Kind::rest}, {u"Processor", u"% User Time", 238, 142, Kind::share},
	{u"Processor", u"% Privileged Time", 238, 144, Kind::share}, {u"Processor", u"% Interrupt Time", 238, 698, Kind::share},
	{u"Processor", u"% Idle Time", 238, 1746, Kind::share},
	{u"Processor Information", u"% Processor Time", 0, 6, Kind::rest}, {u"Processor Information", u"% User Time", 0, 142, Kind::share},
	{u"Processor Information", u"% Privileged Time", 0, 144, Kind::share}, {u"Processor Information", u"% Interrupt Time", 0, 698, Kind::share},
	{u"Processor Information", u"% Idle Time", 0, 1746, Kind::share}, {u"Processor Information", u"% Processor Utility", 0, 0, Kind::share},
	{u"Memory", u"Available Bytes", 4, 24, Kind::value}, {u"Memory", u"Available KBytes", 4, 1380, Kind::value},
	{u"Memory", u"Available MBytes", 4, 1382, Kind::value}, {u"Memory", u"Committed Bytes", 4, 26, Kind::value},
	{u"Memory", u"Commit Limit", 4, 30, Kind::value}, {u"Memory", u"% Committed Bytes In Use", 4, 1406, Kind::portion},
	{u"Memory", u"Cache Bytes", 4, 818, Kind::value},
	{u"System", u"System Up Time", 2, 674, Kind::age}, {u"System", u"Context Switches/sec", 2, 146, Kind::rate},
	{u"System", u"Processor Queue Length", 2, 44, Kind::count}, {u"System", u"Processes", 2, 248, Kind::count},
	{u"System", u"Threads", 2, 250, Kind::count},
	{u"PhysicalDisk", u"% Disk Time", 234, 200, Kind::share}, {u"PhysicalDisk", u"% Idle Time", 234, 1482, Kind::share},
	{u"PhysicalDisk", u"Current Disk Queue Length", 234, 198, Kind::count}, {u"PhysicalDisk", u"Disk Transfers/sec", 234, 212, Kind::rate},
	{u"PhysicalDisk", u"Disk Reads/sec", 234, 214, Kind::rate}, {u"PhysicalDisk", u"Disk Writes/sec", 234, 216, Kind::rate},
	{u"PhysicalDisk", u"Disk Bytes/sec", 234, 218, Kind::rate}, {u"PhysicalDisk", u"Disk Read Bytes/sec", 234, 220, Kind::rate},
	{u"PhysicalDisk", u"Disk Write Bytes/sec", 234, 222, Kind::rate},
	{u"Network Interface", u"Bytes Total/sec", 510, 388, Kind::rate}, {u"Network Interface", u"Bytes Received/sec", 510, 264, Kind::rate},
	{u"Network Interface", u"Bytes Sent/sec", 510, 506, Kind::rate}, {u"Network Interface", u"Packets Received/sec", 510, 266, Kind::rate},
	{u"Network Interface", u"Packets Sent/sec", 510, 452, Kind::rate},
	{u"Process", u"% Processor Time", 230, 6, Kind::share}, {u"Process", u"% User Time", 230, 142, Kind::share},
	{u"Process", u"% Privileged Time", 230, 144, Kind::share}, {u"Process", u"Working Set", 230, 180, Kind::value},
	{u"Process", u"Private Bytes", 230, 186, Kind::value}, {u"Process", u"Page File Bytes", 230, 184, Kind::value},
	{u"Process", u"Thread Count", 230, 680, Kind::count}, {u"Process", u"ID Process", 230, 784, Kind::count}};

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

std::vector<ProgramEntry> programs(const ApiRegistry &registry, ApiCall &call)
{
	const bool wide = call.pointer_width() == 8;
	const uint32_t size = wide ? 568 : 556, threads_at = wide ? 28 : 20, name_at = wide ? 44 : 36;
	std::vector<uint8_t> entry(size);
	std::memcpy(entry.data(), &size, 4);
	const auto at = call.lend(std::move(entry));
	const auto snapshot = serve(registry, call, "CreateToolhelp32Snapshot", {2, 0});
	std::vector<ProgramEntry> found;
	for (bool more = serve(registry, call, "Process32FirstW", {snapshot, at}); more; more = serve(registry, call, "Process32NextW", {snapshot, at})) {
		ProgramEntry program{call.wide(at + name_at, 260), call.load<uint32_t>(at + 8), call.load<uint32_t>(at + threads_at)};
		if (program.name.size() > 4 && equal_fold(program.name.substr(program.name.size() - 4), u".exe"))
			program.name.resize(program.name.size() - 4);
		found.push_back(std::move(program));
	}
	serve(registry, call, "CloseHandle", {snapshot});
	return found;
}

Samples processor_samples(const CounterInfo &info, bool grouped)
{
	const std::u16string_view name = info.name;
	Samples samples;
	const auto times = processor_times();
	for (size_t index = 0; index < times.size(); ++index) {
		const auto &time = times[index];
		const uint64_t part = name == u"% User Time" ? time.user : name == u"% Privileged Time" ? time.system + time.interrupt :
			name == u"% Interrupt Time" ? time.interrupt : name == u"% Idle Time" || info.kind == Kind::rest ? time.idle : time.busy();
		const Sample sample{part, time.busy() + time.idle};
		if (!index)
			samples[u"_Total"] = sample;
		if (!index && grouped)
			samples[u"0,_Total"] = sample;
		if (index)
			samples[(grouped ? u"0," : u"") + digits(index - 1)] = sample;
	}
	return samples;
}

Sample memory_sample(std::u16string_view name)
{
	const auto memory = host_memory();
	const uint64_t committed = memory.limit() - memory.left();
	if (name.starts_with(u"Available"))
		return {memory.available >> (name == u"Available KBytes" ? 10 : name == u"Available MBytes" ? 20 : 0), 0};
	if (name == u"Commit Limit")
		return {memory.limit(), 0};
	return {name == u"Cache Bytes" ? memory.cached : committed, memory.limit()};
}

Samples disk_samples(std::u16string_view name)
{
	const uint64_t now = elapsed();
	const auto disks = disk_counters();
	Samples samples;
	auto &total = samples[u"_Total"];
	for (size_t index = 0; index < disks.size(); ++index) {
		const auto &disk = disks[index];
		uint64_t value = 0;
		if (name == u"% Disk Time")
			value = disk.busy;
		else if (name == u"% Idle Time")
			value = now - disk.busy;
		else if (name == u"Current Disk Queue Length")
			value = disk.waiting;
		else if (name == u"Disk Bytes/sec" || name == u"Disk Read Bytes/sec" || name == u"Disk Write Bytes/sec")
			value = (name == u"Disk Write Bytes/sec" ? 0 : disk.read_bytes) + (name == u"Disk Read Bytes/sec" ? 0 : disk.written_bytes);
		else
			value = (name == u"Disk Writes/sec" ? 0 : disk.reads) + (name == u"Disk Reads/sec" ? 0 : disk.writes);
		// The first disk is the one that holds the system drive.
		samples[digits(index) + (index ? u"" : u" C:")] = {value, now};
		total.value += value;
	}
	// The time of all disks together is their average.
	total.base = name.starts_with(u"%") ? now * std::max<size_t>(1, disks.size()) : now;
	return samples;
}

Samples interface_samples(std::u16string_view name)
{
	Samples samples;
	for (const auto &entry : interface_counters()) {
		const uint64_t value = name == u"Bytes Total/sec" ? entry.received + entry.sent : name == u"Bytes Received/sec" ? entry.received :
			name == u"Bytes Sent/sec" ? entry.sent : name == u"Packets Received/sec" ? entry.packets_received : entry.packets_sent;
		samples[from_utf8(entry.name)] = {value, elapsed()};
	}
	return samples;
}

Samples program_samples(const ApiRegistry &registry, ApiCall &call, std::u16string_view name)
{
	constexpr uint32_t query_information = 0x0400;
	const size_t width = call.pointer_width();
	Samples samples;
	Sample total{0, elapsed()};
	for (const auto &program : programs(registry, call)) {
		uint64_t value = name == u"Thread Count" ? program.threads : program.id;
		if (name.starts_with(u"%") || name == u"Working Set" || name.ends_with(u"Bytes")) {
			value = 0;
			const auto process = serve(registry, call, "OpenProcess", {query_information, 0, program.id});
			if (process && name.starts_with(u"%")) {
				const auto times = call.lend(std::vector<uint8_t>(32));
				if (serve(registry, call, "GetProcessTimes", {process, times, times + 8, times + 16, times + 24}))
					value = (name == u"% User Time" ? 0 : call.load<uint64_t>(times + 16)) + (name == u"% Privileged Time" ? 0 : call.load<uint64_t>(times + 24));
			} else if (process) {
				const uint32_t size = width == 8 ? 72 : 40;
				const auto memory = call.lend(std::vector<uint8_t>(size));
				call.store<uint32_t>(memory, size);
				if (serve(registry, call, "K32GetProcessMemoryInfo", {process, memory, size}))
					value = call.load_pointer(memory + 8 + (name == u"Working Set" ? 1 : 6) * width);
			}
			if (process)
				serve(registry, call, "CloseHandle", {process});
		}
		// Programs of one name are told apart by a number.
		auto instance = program.name;
		for (uint32_t number = 1; samples.contains(instance); ++number)
			instance = program.name + u'#' + digits(number);
		samples[instance] = {value, total.base};
		if (name != u"ID Process")
			total.value += value;
	}
	samples[u"_Total"] = total;
	return samples;
}

// What is counted now for every instance; an object without instances has one of no name.
Samples measure(const ApiRegistry &registry, ApiCall &call, const CounterInfo &info)
{
	const std::u16string_view object = info.object, name = info.name;
	if (object.starts_with(u"Processor"))
		return processor_samples(info, object != u"Processor");
	if (object == u"Memory")
		return {{u"", memory_sample(name)}};
	if (object == u"PhysicalDisk")
		return disk_samples(name);
	if (object == u"Network Interface")
		return interface_samples(name);
	if (object == u"Process")
		return program_samples(registry, call, name);
	Sample sample{0, elapsed()};
	if (name == u"System Up Time") {
		timespec now{};
		clock_gettime(CLOCK_BOOTTIME, &now);
		sample.value = uint64_t(now.tv_sec);
	} else if (name == u"Context Switches/sec") {
		sample.value = kernel_count("ctxt");
	} else if (name == u"Processor Queue Length") {
		const uint64_t running = kernel_count("procs_running"), processors = std::max(1U, std::thread::hardware_concurrency());
		sample.value = running > processors ? running - processors : 0;
	} else {
		for (const auto &program : programs(registry, call))
			sample.value += name == u"Threads" ? program.threads : 1;
	}
	return {{u"", sample}};
}

// \\machine\object(parent/instance#index)\counter, where all but the object and the counter may be missing.
struct CounterPath {
	std::u16string machine, object, instance, counter;
	std::u16string text() const { return (machine.empty() ? u"" : u"\\\\" + machine) + u'\\' + object + (instance.empty() ? u"" : u'(' + instance + u')') + u'\\' + counter; }
};

std::optional<CounterPath> parse_path(std::u16string text)
{
	CounterPath path;
	if (text.starts_with(u"\\\\")) {
		const auto end = text.find(u'\\', 2);
		if (end == text.npos)
			return std::nullopt;
		path.machine = text.substr(2, end - 2);
		text.erase(0, end);
	}
	if (!text.starts_with(u'\\'))
		return std::nullopt;
	// Names of instances may hold parentheses and slashes of their own, so the counter starts after the last ")\".
	const auto close = text.rfind(u")\\"), open = text.find(u'(');
	const bool instance = close != text.npos && open != text.npos && open < close;
	const auto split = instance ? close + 1 : text.find(u'\\', 1);
	if (split == text.npos || split + 1 >= text.size())
		return std::nullopt;
	path.object = text.substr(1, (instance ? open : split) - 1);
	path.instance = instance ? text.substr(open + 1, close - open - 1) : u"";
	path.counter = text.substr(split + 1);
	return path.object.empty() ? std::nullopt : std::optional(path);
}

bool matches(std::u16string_view pattern, std::u16string_view name)
{
	if (pattern.empty() || pattern.front() == u'*')
		return pattern.empty() ? name.empty() : matches(pattern.substr(1), name) || (!name.empty() && matches(pattern, name.substr(1)));
	return !name.empty() && (pattern.front() == u'?' || equal_fold(pattern.substr(0, 1), name.substr(0, 1))) && matches(pattern.substr(1), name.substr(1));
}

const CounterInfo *find_counter(const CounterPath &path, uint32_t &status)
{
	status = no_object;
	for (const auto &info : counters) {
		if (!equal_fold(path.object, info.object))
			continue;
		status = no_counter;
		if (equal_fold(path.counter, info.name)) {
			status = 0;
			return &info;
		}
	}
	return nullptr;
}

class PerformanceCounter : public KernelObject {
public:
	const CounterInfo *info = nullptr;
	CounterPath path;
	uint64_t user_data = 0, query_data = 0;
	int32_t scale = 0;
	Samples before, now;
	uint64_t time = 0;
	int collections = 0;

	// The value of an instance; none before there are the collections it takes.
	std::optional<double> value(const std::u16string &instance) const
	{
		const auto last = now.find(instance), first = before.find(instance);
		if (last == now.end())
			return std::nullopt;
		return worked_out(last->second, first == before.end() ? nullptr : &first->second);
	}
	// The value two samples give; none when the counter needs an earlier one that is missing.
	std::optional<double> worked_out(const Sample &last, const Sample *first) const
	{
		const auto [counted, base] = last;
		if (info->kind == Kind::value || info->kind == Kind::count || info->kind == Kind::age)
			return double(counted);
		if (info->kind == Kind::portion)
			return base ? double(counted) * 100 / double(base) : 0;
		if (!first)
			return std::nullopt;
		// What is counted may start again, as when a disk or an interface comes back.
		const double change = counted > first->value ? double(counted - first->value) : 0;
		const double span = base > first->base ? double(base - first->base) : 0;
		if (info->kind == Kind::rest)
			return span ? std::max(0.0, 100 - change * 100 / span) : 0;
		return span ? change * (info->kind == Kind::rate ? 10000000 : 100) / span : 0;
	}
	std::vector<std::u16string> instances() const
	{
		std::vector<std::u16string> found;
		for (const auto &[name, sample] : now)
			if (matches(path.instance, name))
				found.push_back(name);
		return found;
	}
};

class PerformanceQuery : public KernelObject {
public:
	uint64_t user_data = 0;
	std::vector<uint64_t> handles;
};

struct Formatted {
	uint32_t status = 0;
	uint64_t bits = 0;
};

Formatted format(const PerformanceCounter &counter, double value, uint32_t flags)
{
	constexpr uint32_t format_long = 0x100, format_double = 0x200, format_large = 0x400, no_scale = 0x1000, thousand = 0x2000, no_cap = 0x8000;
	if ((counter.info->kind == Kind::share || counter.info->kind == Kind::rest) && !(flags & no_cap))
		value = std::min(value, 100.0);
	if (!(flags & no_scale))
		for (int32_t step = 0; step < std::abs(counter.scale); ++step)
			value = counter.scale > 0 ? value * 10 : value / 10;
	if (flags & thousand)
		value *= 1000;
	Formatted result;
	if (flags & format_double)
		std::memcpy(&result.bits, &value, 8);
	else if (flags & format_large)
		result.bits = uint64_t(int64_t(value));
	else if (flags & format_long)
		result.bits = uint32_t(int32_t(std::clamp(value, -2147483648.0, 2147483647.0)));
	return result;
}

Formatted format(const PerformanceCounter &counter, const std::u16string &instance, uint32_t flags)
{
	const auto value = counter.value(instance);
	return value ? format(counter, *value, flags) : Formatted{counter.now.contains(instance) ? no_valid_value : no_instance, 0};
}

// A buffer that is missing or short gets the size it needs.
uint32_t give(ApiCall &call, uint64_t buffer, uint64_t size, const std::u16string &text, bool wide)
{
	const uint32_t capacity = call.load<uint32_t>(size), needed = uint32_t(text.size());
	call.store<uint32_t>(size, needed);
	if (!buffer || capacity < needed)
		return more_data;
	if (wide) {
		call.write(buffer, std::span(reinterpret_cast<const uint8_t *>(text.data()), text.size() * 2));
	} else {
		const auto narrow = to_ansi(text, system_ansi_page());
		call.write(buffer, std::span(reinterpret_cast<const uint8_t *>(narrow.data()), narrow.size()));
	}
	return 0;
}

// Strings one after the other, an empty one at their end.
std::u16string string_list(const std::vector<std::u16string> &strings)
{
	std::u16string list;
	for (const auto &text : strings)
		list += text + u'\0';
	return list + u'\0';
}

bool here(const ApiRegistry &registry, ApiCall &call, std::u16string machine)
{
	while (machine.starts_with(u'\\'))
		machine.erase(0, 1);
	if (machine.empty() || machine == u"." || equal_fold(machine, u"localhost"))
		return true;
	const auto name = call.lend(std::vector<uint8_t>(512)), size = call.lend({0, 1, 0, 0});
	return serve(registry, call, "GetComputerNameW", {name, size}) && equal_fold(call.wide(name), machine);
}

std::vector<std::u16string> object_names()
{
	std::vector<std::u16string> names;
	for (const auto &info : counters)
		if (names.empty() || names.back() != info.object)
			names.push_back(info.object);
	return names;
}

// The paths a path with wildcards stands for.
std::vector<std::u16string> expand(const ApiRegistry &registry, ApiCall &call, const CounterPath &path)
{
	std::vector<std::u16string> paths;
	for (const auto &info : counters) {
		if (!matches(path.object, info.object) || !matches(path.counter, info.name))
			continue;
		for (const auto &[instance, sample] : measure(registry, call, info))
			if (matches(path.instance, instance))
				paths.push_back(CounterPath{path.machine, info.object, instance, info.name}.text());
	}
	return paths;
}

void register_queries(ApiRegistry &registry, KernelContext &context)
{
	auto &objects = context.objects;
	for (const bool wide : {true, false}) {
		const std::string letter = wide ? "W" : "A";
		registry.add("PdhOpenQuery" + letter, 3, [&objects](ApiCall &call) {
			if (!call[2]) {
				call.ret(invalid_argument);
				return;
			}
			// Logs of counters are written by the performance monitor alone.
			if (call[0]) {
				call.ret(function_not_found);
				return;
			}
			auto query = std::make_shared<PerformanceQuery>();
			query->user_data = call[1];
			const auto made = objects.add_object(std::move(query));
			call.store_pointer(call[2], made.status ? 0 : made.value);
			call.ret(made.status ? invalid_handle : 0);
		});
		for (const char *name : {"PdhAddCounter", "PdhAddEnglishCounter"})
			registry.add(name + letter, 4, [&registry, &objects, wide](ApiCall &call) {
				const auto query = objects.object_as<PerformanceQuery>(call[0]);
				if (!query || !call[1] || !call[3]) {
					call.ret(query ? invalid_argument : invalid_handle);
					return;
				}
				const auto path = parse_path(wide ? call.wide(call[1], 2048) : from_ansi(call.narrow(call[1], 2048), system_ansi_page()));
				auto counter = std::make_shared<PerformanceCounter>();
				uint32_t status = invalid_path;
				if (path && !here(registry, call, path->machine))
					status = no_machine;
				else if (path)
					counter->info = find_counter(*path, status);
				if (!status) {
					counter->path = *path;
					counter->user_data = call[2];
					counter->query_data = query->user_data;
					// An instance that is not there now may come later, but an object with instances needs one named.
					const bool single = measure(registry, call, *counter->info).contains(u"");
					if (single)
						counter->path.instance.clear();
					else if (path->instance.empty())
						status = no_instance;
				}
				if (status) {
					call.ret(status);
					return;
				}
				const auto made = objects.add_object(std::move(counter));
				if (!made.status)
					query->handles.push_back(made.value);
				call.store_pointer(call[3], made.status ? 0 : made.value);
				call.ret(made.status ? invalid_handle : 0);
			});
	}
	registry.add("PdhRemoveCounter", 1, [&objects](ApiCall &call) {
		const bool known = objects.object_as<PerformanceCounter>(call[0]) != nullptr;
		if (known)
			objects.close(call[0]);
		call.ret(known ? 0 : invalid_handle);
	});
	registry.add("PdhCloseQuery", 1, [&objects](ApiCall &call) {
		const auto query = objects.object_as<PerformanceQuery>(call[0]);
		if (!query) {
			call.ret(invalid_handle);
			return;
		}
		for (const auto handle : query->handles)
			if (objects.object_as<PerformanceCounter>(handle))
				objects.close(handle);
		objects.close(call[0]);
		call.ret(0);
	});
	const auto collect = [&registry, &objects](ApiCall &call, uint64_t time_at) {
		const auto query = objects.object_as<PerformanceQuery>(call[0]);
		if (!query) {
			call.ret(invalid_handle);
			return;
		}
		constexpr uint64_t windows_epoch = 116444736000000000ULL;
		timespec now{};
		clock_gettime(CLOCK_REALTIME, &now);
		const uint64_t time = windows_epoch + uint64_t(now.tv_sec) * 10000000 + uint64_t(now.tv_nsec) / 100;
		uint32_t status = no_data;
		for (const auto handle : query->handles) {
			const auto counter = objects.object_as<PerformanceCounter>(handle);
			if (!counter)
				continue;
			status = 0;
			counter->before = std::move(counter->now);
			counter->now = measure(registry, call, *counter->info);
			counter->time = time;
			++counter->collections;
		}
		if (time_at)
			call.store<uint64_t>(time_at, time);
		call.ret(status);
	};
	registry.add("PdhCollectQueryData", 1, [collect](ApiCall &call) { collect(call, 0); });
	registry.add("PdhCollectQueryDataWithTime", 2, [collect](ApiCall &call) { collect(call, call[1]); });
	registry.add("PdhCollectQueryDataEx", 3, [](ApiCall &call) { call.ret(function_not_found); });
	registry.add("PdhIsRealTimeQuery", 1, [&objects](ApiCall &call) { call.ret(objects.object_as<PerformanceQuery>(call[0]) != nullptr); });
	registry.add("PdhSetCounterScaleFactor", 2, [&objects](ApiCall &call) {
		const auto counter = objects.object_as<PerformanceCounter>(call[0]);
		if (!counter || std::abs(call.i32(1)) > 7) {
			call.ret(counter ? invalid_argument : invalid_handle);
			return;
		}
		counter->scale = call.i32(1);
		call.ret(0);
	});
}

void register_values(ApiRegistry &registry, KernelContext &context)
{
	auto &objects = context.objects;
	// The first instance a path with wildcards matches answers for it.
	const auto instance_of = [](const PerformanceCounter &counter) {
		const auto found = counter.instances();
		return found.empty() ? counter.path.instance : found.front();
	};
	registry.add("PdhGetFormattedCounterValue", 4, [&objects, instance_of](ApiCall &call) {
		const auto counter = objects.object_as<PerformanceCounter>(call[0]);
		if (!counter || !call[3]) {
			call.ret(counter ? invalid_argument : invalid_handle);
			return;
		}
		if (call[2])
			call.store<uint32_t>(call[2], counter->info->type());
		const auto [status, bits] = format(*counter, instance_of(*counter), call.u32(1));
		call.store<uint32_t>(call[3], status);
		call.store<uint64_t>(call[3] + 8, bits);
		call.ret(!counter->collections ? no_data : status ? invalid_data : 0);
	});
	registry.add("PdhGetRawCounterValue", 3, [&objects, instance_of](ApiCall &call) {
		const auto counter = objects.object_as<PerformanceCounter>(call[0]);
		if (!counter || !call[2]) {
			call.ret(counter ? invalid_argument : invalid_handle);
			return;
		}
		if (call[1])
			call.store<uint32_t>(call[1], counter->info->type());
		const auto found = counter->now.find(instance_of(*counter));
		std::vector<uint8_t> raw(40);
		const uint32_t status = found == counter->now.end() ? no_data : 0, count = 1;
		const uint64_t first = status ? 0 : found->second.value, second = status ? 0 : found->second.base;
		std::memcpy(raw.data(), &status, 4);
		std::memcpy(raw.data() + 4, &counter->time, 8);
		std::memcpy(raw.data() + 16, &first, 8);
		std::memcpy(raw.data() + 24, &second, 8);
		std::memcpy(raw.data() + 32, &count, 4);
		call.write(call[2], raw);
		call.ret(0);
	});
	for (const bool wide : {true, false})
		// PdhGetFormattedCounterArray(counter, format, size, count, items): each item's name and value, the names after all items.
		registry.add(std::string("PdhGetFormattedCounterArray") + (wide ? "W" : "A"), 5, [&objects, wide](ApiCall &call) {
			const auto counter = objects.object_as<PerformanceCounter>(call[0]);
			if (!counter || !call[2] || !call[3]) {
				call.ret(counter ? invalid_argument : invalid_handle);
				return;
			}
			if (!counter->collections) {
				call.ret(no_data);
				return;
			}
			constexpr size_t item = 24;
			const auto names = counter->instances();
			std::vector<uint8_t> bytes(names.size() * item);
			for (size_t index = 0; index < names.size(); ++index) {
				const uint64_t at = call[4] + bytes.size();
				const auto [status, bits] = format(*counter, names[index], call.u32(1));
				std::memcpy(bytes.data() + index * item, &at, call.pointer_width());
				std::memcpy(bytes.data() + index * item + 8, &status, 4);
				std::memcpy(bytes.data() + index * item + 16, &bits, 8);
				const auto text = names[index] + u'\0';
				const auto narrow = to_ansi(text, system_ansi_page());
				const auto *data = wide ? reinterpret_cast<const uint8_t *>(text.data()) : reinterpret_cast<const uint8_t *>(narrow.data());
				bytes.insert(bytes.end(), data, data + (wide ? text.size() * 2 : narrow.size()));
			}
			const uint32_t capacity = call.load<uint32_t>(call[2]);
			call.store<uint32_t>(call[2], uint32_t(bytes.size()));
			call.store<uint32_t>(call[3], uint32_t(names.size()));
			if (!call[4] || capacity < bytes.size()) {
				call.ret(more_data);
				return;
			}
			call.write(call[4], bytes);
			call.ret(0);
		});
}

// What a counter tells about itself: a structure whose strings follow it.
void register_facts(ApiRegistry &registry, KernelContext &context)
{
	auto &objects = context.objects;
	for (const bool wide : {true, false})
		// PdhGetCounterInfo(counter, with its explanation, size, info)
		registry.add(std::string("PdhGetCounterInfo") + (wide ? "W" : "A"), 4, [&registry, &objects, wide](ApiCall &call) {
			const auto counter = objects.object_as<PerformanceCounter>(call[0]);
			const bool asked = call[2] && (call[3] || !call.load<uint32_t>(call[2]));
			if (!counter || !asked) {
				call.ret(asked ? invalid_handle : invalid_argument);
				return;
			}
			const size_t width = call.pointer_width();
			const auto place = [&](size_t in_64, size_t in_32) { return width == 8 ? in_64 : in_32; };
			std::vector<uint8_t> bytes(place(112, 68));
			const auto number = [&](size_t at, uint64_t value, size_t size) { std::memcpy(bytes.data() + at, &value, size); };
			const auto string = [&](size_t at, const std::u16string &text) {
				number(at, call[3] + bytes.size(), width);
				const auto ended = text + u'\0';
				const auto narrow = to_ansi(ended, system_ansi_page());
				const auto *data = wide ? reinterpret_cast<const uint8_t *>(ended.data()) : reinterpret_cast<const uint8_t *>(narrow.data());
				bytes.insert(bytes.end(), data, data + (wide ? ended.size() * 2 : narrow.size()));
			};
			const auto name = call.lend(std::vector<uint8_t>(512)), size = call.lend({0, 1, 0, 0});
			auto path = counter->path;
			if (path.machine.empty() && serve(registry, call, "GetComputerNameW", {name, size}))
				path.machine = call.wide(name);
			number(4, counter->info->type(), 4);
			number(16, uint32_t(counter->scale), 4);
			number(20, uint32_t(counter->info->kind == Kind::age ? -5 : counter->info->kind == Kind::count), 4);
			number(24, counter->user_data, width);
			number(place(32, 28), counter->query_data, width);
			string(place(40, 32), path.text());
			string(place(48, 36), u"\\\\" + path.machine);
			string(place(56, 40), counter->info->object);
			if (!path.instance.empty())
				string(place(64, 44), path.instance);
			string(place(88, 56), counter->info->name);
			number(0, bytes.size(), 4);
			const uint32_t capacity = call.load<uint32_t>(call[2]);
			call.store<uint32_t>(call[2], uint32_t(bytes.size()));
			if (!call[3] || capacity < bytes.size()) {
				call.ret(more_data);
				return;
			}
			call.write(call[3], bytes);
			call.ret(0);
		});
	// PdhCalculateCounterFromRawValue(counter, format, last, first, value)
	registry.add("PdhCalculateCounterFromRawValue", 5, [&objects](ApiCall &call) {
		const auto counter = objects.object_as<PerformanceCounter>(call[0]);
		if (!counter || !call[2] || !call[4]) {
			call.ret(counter ? invalid_argument : invalid_handle);
			return;
		}
		const auto sample = [&](uint64_t at) { return Sample{call.load<uint64_t>(at + 16), call.load<uint64_t>(at + 24)}; };
		const auto last = sample(call[2]), first = call[3] ? sample(call[3]) : Sample();
		const auto value = counter->worked_out(last, call[3] ? &first : nullptr);
		const auto [status, bits] = value ? format(*counter, *value, call.u32(1)) : Formatted{no_valid_value, 0};
		call.store<uint32_t>(call[4], status);
		call.store<uint64_t>(call[4] + 8, bits);
		call.ret(status);
	});
	registry.add("PdhGetCounterTimeBase", 2, [&objects](ApiCall &call) {
		const bool known = objects.object_as<PerformanceCounter>(call[0]) != nullptr;
		if (known && call[1])
			call.store<uint64_t>(call[1], 10000000);
		call.ret(!known ? invalid_handle : call[1] ? 0 : invalid_argument);
	});
	// Counters come from the machine as it runs, and there are no logs of them.
	registry.add("PdhSetDefaultRealTimeDataSource", 1, [](ApiCall &call) {
		constexpr uint32_t already_chosen = 0x800007dc;
		call.ret(already_chosen);
	});
	for (const char *name : {"PdhGetLogFileTypeW", "PdhGetLogFileTypeA"})
		registry.add(name, 2, [](ApiCall &call) {
			constexpr uint32_t cannot_open_log = 0xc0000bca;
			if (call[1])
				call.store<uint32_t>(call[1], 0);
			call.ret(call[0] && call[1] ? cannot_open_log : invalid_argument);
		});
}

void register_paths(ApiRegistry &registry)
{
	for (const bool wide : {true, false}) {
		const std::string letter = wide ? "W" : "A";
		const auto text = [wide](ApiCall &call, uint64_t address) {
			return !address ? std::u16string() : wide ? call.wide(address, 2048) : from_ansi(call.narrow(address, 2048), system_ansi_page());
		};
		registry.add("PdhValidatePath" + letter, 1, [&registry, text](ApiCall &call) {
			const auto path = parse_path(text(call, call[0]));
			uint32_t status = invalid_path;
			if (path && !here(registry, call, path->machine))
				status = no_machine;
			else if (const auto *info = path ? find_counter(*path, status) : nullptr) {
				const auto samples = measure(registry, call, *info);
				status = std::any_of(samples.begin(), samples.end(), [&](const auto &entry) { return matches(path->instance, entry.first); }) ? 0 : no_instance;
			}
			call.ret(status);
		});
		// PDH_COUNTER_PATH_ELEMENTS: machine, object, instance, parent, the instance's number, counter.
		registry.add("PdhMakeCounterPath" + letter, 4, [text, wide](ApiCall &call) {
			const size_t width = call.pointer_width();
			const auto field = [&](size_t index) { return text(call, call.load_pointer(call[0] + index * width)); };
			CounterPath path{field(0), field(1), field(2), field(5)};
			const auto parent = field(3);
			const uint32_t number = call.load<uint32_t>(call[0] + 4 * width);
			if (path.object.empty() || path.counter.empty()) {
				call.ret(invalid_argument);
				return;
			}
			while (path.machine.starts_with(u'\\'))
				path.machine.erase(0, 1);
			if (!path.instance.empty() && !parent.empty())
				path.instance = parent + u'/' + path.instance;
			if (!path.instance.empty() && number && number != UINT32_MAX)
				path.instance += u'#' + digits(number);
			call.ret(give(call, call[1], call[2], path.text() + u'\0', wide));
		});
		registry.add("PdhParseCounterPath" + letter, 4, [text, wide](ApiCall &call) {
			const size_t width = call.pointer_width();
			const auto path = parse_path(text(call, call[0]));
			if (!path || !call[2]) {
				call.ret(path ? invalid_argument : invalid_path);
				return;
			}
			auto instance = path->instance;
			uint32_t number = UINT32_MAX;
			if (const auto hash = instance.rfind(u'#'); hash != instance.npos && hash + 1 < instance.size() && instance.find_first_not_of(u"0123456789", hash + 1) == instance.npos) {
				number = 0;
				for (const auto digit : instance.substr(hash + 1))
					number = number * 10 + uint32_t(digit - u'0');
				instance.resize(hash);
			}
			std::u16string parent;
			if (const auto slash = instance.find(u'/'); slash != instance.npos) {
				parent = instance.substr(0, slash);
				instance.erase(0, slash + 1);
			}
			std::vector<uint8_t> bytes(6 * width);
			std::memcpy(bytes.data() + 4 * width, &number, 4);
			const std::pair<size_t, std::u16string> fields[] = {{0, path->machine.empty() ? u"" : u"\\\\" + path->machine}, {1, path->object}, {2, instance}, {3, parent}, {5, path->counter}};
			for (const auto &[index, value] : fields) {
				if (value.empty())
					continue;
				const uint64_t at = call[1] + bytes.size();
				std::memcpy(bytes.data() + index * width, &at, width);
				const auto ended = value + u'\0';
				const auto narrow = to_ansi(ended, system_ansi_page());
				const auto *data = wide ? reinterpret_cast<const uint8_t *>(ended.data()) : reinterpret_cast<const uint8_t *>(narrow.data());
				bytes.insert(bytes.end(), data, data + (wide ? ended.size() * 2 : narrow.size()));
			}
			const uint32_t capacity = call.load<uint32_t>(call[2]);
			call.store<uint32_t>(call[2], uint32_t(bytes.size()));
			if (!call[1] || capacity < bytes.size()) {
				call.ret(more_data);
				return;
			}
			call.write(call[1], bytes);
			call.ret(0);
		});
		const auto expand_path = [&registry, text, wide](ApiCall &call, uint64_t from, uint64_t list, uint64_t size) {
			const auto path = parse_path(text(call, from));
			if (!path || !size) {
				call.ret(path ? invalid_argument : invalid_path);
				return;
			}
			const auto paths = expand(registry, call, *path);
			call.ret(paths.empty() ? no_object : give(call, list, size, string_list(paths), wide));
		};
		registry.add("PdhExpandCounterPath" + letter, 3, [expand_path](ApiCall &call) { expand_path(call, call[0], call[1], call[2]); });
		registry.add("PdhExpandWildCardPath" + letter, 5, [expand_path](ApiCall &call) { expand_path(call, call[1], call[2], call[3]); });
	}
}

void register_lists(ApiRegistry &registry)
{
	for (const bool wide : {true, false}) {
		const std::string letter = wide ? "W" : "A";
		const auto text = [wide](ApiCall &call, uint64_t address) {
			return !address ? std::u16string() : wide ? call.wide(address, 1024) : from_ansi(call.narrow(address, 1024), system_ansi_page());
		};
		registry.add("PdhConnectMachine" + letter, 1, [&registry, text](ApiCall &call) { call.ret(here(registry, call, text(call, call[0])) ? 0 : no_machine); });
		registry.add("PdhEnumObjects" + letter, 6, [&registry, text, wide](ApiCall &call) {
			if (!here(registry, call, text(call, call[1])))
				call.ret(no_machine);
			else
				call.ret(call[3] ? give(call, call[2], call[3], string_list(object_names()), wide) : invalid_argument);
		});
		// PdhEnumObjectItems(source, machine, object, counters, their size, instances, their size, detail, flags)
		registry.add("PdhEnumObjectItems" + letter, 9, [&registry, text, wide](ApiCall &call) {
			const auto object = text(call, call[2]);
			std::vector<std::u16string> names, instances;
			for (const auto &info : counters) {
				if (!equal_fold(object, info.object))
					continue;
				if (names.empty())
					for (const auto &[instance, sample] : measure(registry, call, info))
						if (!instance.empty())
							instances.push_back(instance);
				names.push_back(info.name);
			}
			if (names.empty() || !call[4] || !call[6]) {
				call.ret(names.empty() ? no_object : invalid_argument);
				return;
			}
			const auto first = give(call, call[3], call[4], string_list(names), wide);
			// An object without instances needs no room for them.
			if (instances.empty()) {
				call.store<uint32_t>(call[6], 0);
				call.ret(first);
				return;
			}
			const auto second = give(call, call[5], call[6], string_list(instances), wide);
			call.ret(first ? first : second);
		});
		registry.add("PdhLookupPerfNameByIndex" + letter, 4, [text, wide](ApiCall &call) {
			const uint32_t wanted = call.u32(1);
			for (const auto &info : counters)
				if (wanted && call[3] && (info.object_index == wanted || info.index == wanted)) {
					call.ret(give(call, call[2], call[3], std::u16string(info.object_index == wanted ? info.object : info.name) + u'\0', wide));
					return;
				}
			call.ret(call[3] ? string_not_found : invalid_argument);
		});
		registry.add("PdhLookupPerfIndexByName" + letter, 3, [text](ApiCall &call) {
			const auto wanted = text(call, call[1]);
			for (const auto &info : counters) {
				const uint32_t index = equal_fold(wanted, info.object) ? info.object_index : equal_fold(wanted, info.name) ? info.index : 0;
				if (index && call[2]) {
					call.store<uint32_t>(call[2], index);
					call.ret(0);
					return;
				}
			}
			call.ret(call[2] ? string_not_found : invalid_argument);
		});
	}
	registry.add("PdhGetDllVersion", 1, [](ApiCall &call) {
		constexpr uint32_t version = 0x0503;
		if (call[0])
			call.store<uint32_t>(call[0], version);
		call.ret(call[0] ? 0 : invalid_argument);
	});
}

}

void register_performance_api(ApiRegistry &registry, KernelContext &context)
{
	register_queries(registry, context);
	register_values(registry, context);
	register_facts(registry, context);
	register_paths(registry);
	register_lists(registry);
}

}
