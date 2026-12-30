#include "opencl.h"

#include <algorithm>
#include <cstring>

namespace raven::opencl {

std::vector<uint8_t> host_value(const State &state, const char *function, std::initializer_list<uint64_t> objects, uint32_t what, int32_t &error)
{
	const std::vector<uint64_t> given(objects);
	const auto ask = [&](uint64_t size, uint64_t value, uint64_t needed) {
		return given.size() == 1 ? state.library.status(function, given[0], what, size, value, needed)
			: state.library.status(function, given[0], given[1], what, size, value, needed);
	};
	uint64_t size = 0;
	error = ask(0, 0, at(&size));
	std::vector<uint8_t> bytes(error ? 0 : size);
	if (!bytes.empty())
		error = ask(size, at(bytes.data()), 0);
	return bytes;
}

namespace {

// What the bytes of an answer are where the two sides differ: sizes and pointers are as wide as the program, and objects are its numbers.
struct Meaning {
	uint32_t what;
	bool size;
	Kind kind;
};

constexpr Meaning meanings[] = {
	{0x1004, true, {}}, {0x1005, true, {}}, {0x1011, true, {}}, {0x1012, true, {}}, {0x1013, true, {}}, {0x1014, true, {}}, {0x1015, true, {}}, {0x1017, true, {}},
	{0x1025, true, {}}, {0x1031, false, Kind::platform}, {0x1040, true, {}}, {0x1041, true, {}}, {0x1042, false, Kind::device}, {0x1044, true, {}},
	{0x1046, true, {}}, {0x1049, true, {}}, {0x104d, true, {}}, {0x1054, true, {}}, {0x1067, true, {}},
	{0x1081, false, Kind::device}, {0x1082, true, {}}, {0x1090, false, Kind::context}, {0x1091, false, Kind::device}, {0x1095, false, Kind::queue},
	{0x1102, true, {}}, {0x1106, false, Kind::context}, {0x1107, false, Kind::memory}, {0x1108, true, {}}, {0x1111, true, {}}, {0x1112, true, {}},
	{0x1113, true, {}}, {0x1114, true, {}}, {0x1115, true, {}}, {0x1116, true, {}}, {0x1117, true, {}}, {0x1118, false, Kind::memory},
	{0x1151, false, Kind::context}, {0x1161, false, Kind::context}, {0x1163, false, Kind::device}, {0x1165, true, {}}, {0x1167, true, {}}, {0x1185, true, {}},
	{0x1193, false, Kind::context}, {0x1194, false, Kind::program}, {0x11b0, true, {}}, {0x11b1, true, {}}, {0x11b3, true, {}}, {0x11b5, true, {}},
	{0x11d0, false, Kind::queue}, {0x11d4, false, Kind::context},
};

constexpr uint32_t context_properties = 0x1082, context_platform = 0x1084;

std::vector<uint8_t> for_program(Parameters &given, uint32_t what, std::vector<uint8_t> bytes)
{
	const auto *const found = std::find_if(std::begin(meanings), std::end(meanings), [what](const Meaning &meaning) { return meaning.what == what; });
	if (found == std::end(meanings) || bytes.size() % 8)
		return bytes;
	std::vector<uint8_t> converted;
	uint64_t before = 0;
	for (size_t place = 0; place < bytes.size(); place += 8) {
		uint64_t value = 0;
		std::memcpy(&value, bytes.data() + place, 8);
		const bool platform = what == context_properties && before == context_platform && place / 8 % 2;
		before = value;
		if (!found->size || platform)
			value = given.state.handles.give(value, platform ? Kind::platform : found->kind);
		else if (given.width == 4)
			value = std::min<uint64_t>(value, UINT32_MAX);
		const auto *const start = reinterpret_cast<const uint8_t *>(&value);
		converted.insert(converted.end(), start, start + given.width);
	}
	return converted;
}

// The extensions raven-clinterop.dll has the functions of.
constexpr std::string_view shared_extensions[]{"cl_khr_d3d10_sharing", "cl_khr_d3d11_sharing", "cl_khr_gl_sharing"};

// Whether an extension needs neither the drawing libraries of Windows nor functions this library does not have.
bool offered(std::string_view name)
{
	static constexpr std::string_view left_out[]{"_gl_", "_d3d", "_dx9", "_egl", "command_buffer", "external", "terminate_context", "create_command_queue",
		"suggested_local", "unified_shared_memory", "va_api", "accelerator", "simultaneous_sharing", "_svm", "_icd", "_il_program", "p2p"};
	return std::none_of(std::begin(left_out), std::end(left_out), [&](std::string_view part) { return name.find(part) != name.npos; });
}

// Whether something is shared with the drawing libraries: a card or the processor, or a platform with one.
bool draws(const State &state, Kind kind, uint64_t object)
{
	constexpr uint32_t device_type = 0x1000;
	constexpr uint64_t processor_or_card = 2 | 4;
	uint32_t count = 0;
	if (kind == Kind::device)
		return host_number<uint64_t>(state, "clGetDeviceInfo", object, device_type) & processor_or_card;
	return !state.library.status("clGetDeviceIDs", object, processor_or_card, 0, 0, at(&count)) && count;
}

std::vector<uint8_t> extensions(std::string_view text, bool sharing)
{
	std::string kept;
	while (!text.empty()) {
		const auto name = text.substr(0, text.find(' '));
		text.remove_prefix(std::min(text.size(), name.size() + 1));
		if (!name.empty() && name.front() && offered(name))
			kept += std::string(kept.empty() ? "" : " ") + std::string(name.substr(0, name.find('\0')));
	}
	for (const auto name : shared_extensions)
		if (sharing)
			kept += std::string(kept.empty() ? "" : " ") + std::string(name);
	return {kept.c_str(), kept.c_str() + kept.size() + 1};
}

// The same as the entries OpenCL 3 lists them in: a version, and a name of 64 bytes.
std::vector<uint8_t> extension_entries(const std::vector<uint8_t> &listed, bool sharing)
{
	constexpr size_t room = 64, entry = 4 + room;
	constexpr uint32_t first_version = 1U << 22;
	std::vector<uint8_t> kept;
	for (size_t place = 0; place + entry <= listed.size(); place += entry) {
		const auto *const name = reinterpret_cast<const char *>(listed.data() + place + 4);
		if (offered({name, strnlen(name, room)}))
			kept.insert(kept.end(), listed.begin() + ptrdiff_t(place), listed.begin() + ptrdiff_t(place + entry));
	}
	for (const auto name : shared_extensions)
		if (sharing) {
			kept.resize(kept.size() + entry);
			std::memcpy(kept.data() + kept.size() - entry, &first_version, 4);
			std::memcpy(kept.data() + kept.size() - room, name.data(), name.size());
		}
	return kept;
}

// The properties a context was made with, what is shared again among them.
std::vector<uint8_t> shared_properties(Parameters &given, uint64_t context, std::vector<uint8_t> bytes)
{
	const auto with = given.state.shares(Kind::context, context);
	if (!with)
		return bytes;
	std::vector<uint64_t> values{with->version == 10 ? 0x4014U : with->version ? 0x401dU : 0x2008U, with->resource};
	if (with->surface)
		values.insert(values.end(), {0x200b, with->surface});
	values.push_back(0);
	bytes.resize(bytes.size() < given.width ? 0 : bytes.size() - given.width);
	for (const auto value : values)
		bytes.insert(bytes.end(), reinterpret_cast<const uint8_t *>(&value), reinterpret_cast<const uint8_t *>(&value) + given.width);
	return bytes;
}

// Puts an answer where the program wants it: its room, the address and where its size goes are the last three parameters.
void answer(Parameters &given, const std::vector<uint8_t> &bytes, uint64_t room, uint64_t value, uint64_t needed)
{
	if (value && room < bytes.size())
		return given.done(invalid_value);
	if (value)
		given.call.write(value, bytes);
	if (needed)
		given.call.store_pointer(needed, bytes.size());
	given.done(success);
}

// The binaries of a program, each at the address the program gives for it.
void put_binaries(Parameters &given, uint64_t program, uint64_t room, uint64_t value, uint64_t needed)
{
	constexpr uint32_t binary_sizes = 0x1165, binaries = 0x1166;
	int32_t error = 0;
	const auto listed = host_value(given.state, "clGetProgramInfo", {program}, binary_sizes, error);
	const size_t count = listed.size() / 8;
	if (error || (value && room < count * given.width))
		return given.done(error ? error : invalid_value);
	if (needed)
		given.call.store_pointer(needed, count * given.width);
	if (!value)
		return given.done(success);
	std::vector<uint64_t> sizes(count);
	std::memcpy(sizes.data(), listed.data(), count * 8);
	std::vector<std::vector<uint8_t>> data;
	std::vector<uint64_t> places;
	for (const auto size : sizes) {
		data.emplace_back(size);
		places.push_back(at(data.back().data()));
	}
	error = given.state.library.status("clGetProgramInfo", program, binaries, count * 8, at(places.data()), 0);
	for (size_t index = 0; !error && index < count; ++index)
		if (const auto target = given.call.load_pointer(value + index * given.width); target && sizes[index])
			given.call.write(target, data[index]);
	given.done(error);
}

struct Question {
	const char *name;
	Kind kind;
	// A second object the question is about, or the number of an argument.
	bool device = false, index = false;
};

void ask(Parameters &given, const Question &question)
{
	constexpr uint32_t platform_extensions = 0x904, device_extensions = 0x1030, platform_entries = 0x907, device_entries = 0x1060,
		shared_memory = 0x1053, host_pointer = 0x1103, memory_flags = 0x1101,
		program_binaries = 0x1166;
	constexpr uint64_t use_host_pointer = 8, copy_host_pointer = 32;
	const auto object = given.object(question.kind);
	const auto second = question.device ? given.object(Kind::device) : question.index ? given.number() : 0;
	const auto what = given.number();
	const auto room = given.size(), value = given.pointer(), needed = given.pointer();
	if (given.refused)
		return given.done(given.refused);
	if (question.kind == Kind::program && !question.device && what == program_binaries)
		return put_binaries(given, object, room, value, needed);
	int32_t error = 0;
	std::vector<uint8_t> bytes;
	if (answer_shared(given, question.kind, object, what, bytes, error))
		return error ? given.done(error) : answer(given, bytes, room, value, needed);
	bytes = question.device || question.index ? host_value(given.state, question.name, {object, second}, what, error)
		: host_value(given.state, question.name, {object}, what, error);
	if (error)
		return given.done(error);
	if (what == platform_extensions || what == device_extensions)
		bytes = extensions(std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()), draws(given.state, question.kind, object));
	else if (what == platform_entries || what == device_entries)
		bytes = extension_entries(bytes, draws(given.state, question.kind, object));
	else if (what == shared_memory)
		std::fill(bytes.begin(), bytes.end(), uint8_t(0));
	else if (question.kind == Kind::memory && (what == host_pointer || what == memory_flags)) {
		// The object has the program's memory, which the host copied.
		std::lock_guard guard(given.state.lock);
		const auto found = given.state.host_pointers.find(object);
		uint64_t number = found == given.state.host_pointers.end() ? 0 : found->second;
		if (what == memory_flags) {
			const bool own = number != 0;
			std::memcpy(&number, bytes.data(), 8);
			if (own)
				number = (number & ~copy_host_pointer) | use_host_pointer;
		}
		bytes.resize(what == memory_flags ? 8 : given.width);
		std::memcpy(bytes.data(), &number, bytes.size());
	}
	bytes = for_program(given, what, std::move(bytes));
	if (question.kind == Kind::context && what == context_properties)
		bytes = shared_properties(given, object, std::move(bytes));
	answer(given, bytes, room, value, needed);
}

// Every value of a question about sub-groups, asked with or answered, is a size.
void ask_sub_groups(Parameters &given)
{
	const auto kernel = given.object(Kind::kernel), device = given.object(Kind::device);
	const auto what = given.number();
	const auto given_size = given.size(), given_at = given.pointer(), room = given.size(), value = given.pointer(), needed = given.pointer();
	std::vector<uint64_t> asked;
	uint64_t answers[8]{}, size = 0;
	for (uint64_t place = 0; given_at && place < std::min<uint64_t>(given_size, 8 * given.width); place += given.width)
		asked.push_back(given.call.load_pointer(given_at + place));
	if (given.refused)
		return given.done(given.refused);
	if (const auto error = given.state.library.status("clGetKernelSubGroupInfo", kernel, device, what, asked.size() * 8, asked.empty() ? 0 : at(asked.data()),
		value ? std::min<uint64_t>(room / given.width, 8) * 8 : 0, value ? at(answers) : 0, at(&size)))
		return given.done(error);
	for (uint64_t index = 0; value && index < std::min<uint64_t>(size / 8, 8); ++index)
		given.call.store_pointer(value + index * given.width, answers[index]);
	if (needed)
		given.call.store_pointer(needed, size / 8 * given.width);
	given.done(success);
}

void read_timers(Parameters &given, const char *name, bool both)
{
	const auto device = given.object(Kind::device);
	const auto device_at = both ? given.pointer() : 0, host_at = given.pointer();
	uint64_t device_time = 0, host_time = 0;
	if (!host_at || (both && !device_at))
		given.refuse(invalid_value);
	if (given.refused)
		return given.done(given.refused);
	const auto &library = given.state.library;
	const auto error = both ? library.status(name, device, at(&device_time), at(&host_time)) : library.status(name, device, at(&host_time));
	if (!error && both)
		given.call.store<uint64_t>(device_at, device_time);
	if (!error)
		given.call.store<uint64_t>(host_at, host_time);
	given.done(error);
}

// Lists of objects: how many there are, and as many as the program has room for.
void put_list(Parameters &given, const std::vector<uint64_t> &found, Kind kind, uint32_t room, uint64_t list, uint64_t count)
{
	if (list)
		for (size_t index = 0; index < std::min<size_t>(room, found.size()); ++index)
			given.store_object(list + index * given.width, found[index], kind);
	if (count)
		given.call.store<uint32_t>(count, uint32_t(found.size()));
	given.done(success);
}

void list_platforms(Parameters &given)
{
	const auto room = given.number();
	const auto list = given.pointer(), count = given.pointer();
	uint32_t found = 0;
	if ((!list && !count) || (list && !room))
		return given.done(invalid_value);
	const auto &library = given.state.library;
	const auto error = library.there() ? library.status("clGetPlatformIDs", 0, 0, at(&found)) : int32_t(platform_not_found);
	if (error || !found) {
		if (count)
			given.call.store<uint32_t>(count, 0);
		return given.done(error ? error : platform_not_found);
	}
	std::vector<uint64_t> platforms(found);
	library.status("clGetPlatformIDs", found, at(platforms.data()), 0);
	put_list(given, platforms, Kind::platform, room, list, count);
}

void list_devices(Parameters &given)
{
	const auto platform = given.object(Kind::platform);
	const auto type = given.wide();
	const auto room = given.number();
	const auto list = given.pointer(), count = given.pointer();
	uint32_t found = 0;
	if (given.refused || (!list && !count) || (list && !room))
		return given.done(given.refused ? given.refused : invalid_value);
	const auto &library = given.state.library;
	if (const auto error = library.status("clGetDeviceIDs", platform, type, 0, 0, at(&found))) {
		if (count)
			given.call.store<uint32_t>(count, 0);
		return given.done(error);
	}
	std::vector<uint64_t> devices(found);
	library.status("clGetDeviceIDs", platform, type, found, at(devices.data()), 0);
	put_list(given, devices, Kind::device, room, list, count);
}

void divide_device(Parameters &given)
{
	const auto device = given.object(Kind::device);
	const auto properties = given.pointer();
	const auto room = given.number();
	const auto list = given.pointer(), count = given.pointer();
	std::vector<uint64_t> wanted;
	uint32_t found = 0;
	for (uint64_t place = properties; place && (wanted.empty() || wanted.back()) && wanted.size() < 64; place += given.width)
		wanted.push_back(given.call.load_pointer(place));
	if (given.refused || wanted.empty())
		return given.done(given.refused ? given.refused : invalid_value);
	const auto &library = given.state.library;
	if (const auto error = library.status("clCreateSubDevices", device, at(wanted.data()), 0, 0, at(&found)))
		return given.done(error);
	std::vector<uint64_t> devices(found);
	if (list)
		if (const auto error = library.status("clCreateSubDevices", device, at(wanted.data()), found, at(devices.data()), 0))
			return given.done(error);
	put_list(given, devices, Kind::device, room, list, count);
}

}

void add_questions(const Adder &add)
{
	add("clGetPlatformIDs", 3, 0, list_platforms);
	add("clGetDeviceIDs", 5, 1, list_devices);
	add("clCreateSubDevices", 5, 0, divide_device);
	add("clGetKernelSubGroupInfo", 8, 0, ask_sub_groups);
	add("clGetDeviceAndHostTimer", 3, 0, [](Parameters &given) { read_timers(given, "clGetDeviceAndHostTimer", true); });
	add("clGetHostTimer", 2, 0, [](Parameters &given) { read_timers(given, "clGetHostTimer", false); });
	static constexpr Question questions[]{{"clGetPlatformInfo", Kind::platform}, {"clGetDeviceInfo", Kind::device}, {"clGetContextInfo", Kind::context},
		{"clGetCommandQueueInfo", Kind::queue}, {"clGetMemObjectInfo", Kind::memory}, {"clGetImageInfo", Kind::memory}, {"clGetPipeInfo", Kind::memory},
		{"clGetSamplerInfo", Kind::sampler}, {"clGetProgramInfo", Kind::program}, {"clGetProgramBuildInfo", Kind::program, true}, {"clGetKernelInfo", Kind::kernel},
		{"clGetKernelArgInfo", Kind::kernel, false, true}, {"clGetKernelWorkGroupInfo", Kind::kernel, true}, {"clGetEventInfo", Kind::event},
		{"clGetEventProfilingInfo", Kind::event}};
	for (const auto &question : questions)
		add(question.name, question.device || question.index ? 6 : 5, 0, [&question](Parameters &given) { ask(given, question); });

	// The objects count who holds them; the program's number for one goes with its last reference.
	static constexpr struct {
		const char *retain, *release, *question;
		Kind kind;
		uint32_t references;
	} counted[]{{"clRetainDevice", "clReleaseDevice", "clGetDeviceInfo", Kind::device, 0x1047}, {"clRetainContext", "clReleaseContext", "clGetContextInfo", Kind::context, 0x1080},
		{"clRetainCommandQueue", "clReleaseCommandQueue", "clGetCommandQueueInfo", Kind::queue, 0x1092}, {"clRetainMemObject", "clReleaseMemObject", "clGetMemObjectInfo", Kind::memory, 0x1105},
		{"clRetainSampler", "clReleaseSampler", "clGetSamplerInfo", Kind::sampler, 0x1150}, {"clRetainProgram", "clReleaseProgram", "clGetProgramInfo", Kind::program, 0x1160},
		{"clRetainKernel", "clReleaseKernel", "clGetKernelInfo", Kind::kernel, 0x1192}, {"clRetainEvent", "clReleaseEvent", "clGetEventInfo", Kind::event, 0x11d2}};
	for (const auto &one : counted) {
		add(one.retain, 1, 0, [&one](Parameters &given) {
			const auto object = given.object(one.kind);
			const auto error = given.refused ? given.refused : given.state.library.status(one.retain, object);
			if (one.kind == Kind::event && object && !error) {
				std::lock_guard guard(given.state.lock);
				++given.state.event_holds[object];
			}
			if (object && !error)
				given.state.count_shared(one.kind, object, true);
			given.done(error);
		});
		add(one.release, 1, 0, [&one](Parameters &given) {
			auto &state = given.state;
			const auto object = given.object(one.kind);
			if (given.refused || !object)
				return given.done(given.refused ? given.refused : state.library.status(one.release, object));
			// A device that was not divided counts none. The host holds an event itself for a moment after its command is done, so the
			// program's own references are counted for those.
			bool last = one.kind != Kind::device && one.kind != Kind::event && host_number<uint32_t>(state, one.question, object, one.references) == 1;
			if (one.kind == Kind::event) {
				std::lock_guard guard(state.lock);
				const auto held = state.event_holds.find(object);
				last = held == state.event_holds.end();
				if (!last && !--held->second)
					state.event_holds.erase(held);
			}
			const auto number = given.call[0];
			const bool unshared = state.count_shared(one.kind, object, false);
			const auto error = state.library.status(one.release, object);
			if (unshared)
				state.share("RavenShareForget", {number});
			last = last || unshared;
			if (last && !error) {
				state.handles.forget(object, one.kind);
				std::lock_guard guard(state.lock);
				state.host_pointers.erase(object);
				if (one.kind == Kind::event)
					state.labels.erase(object);
			}
			given.done(error);
		});
	}
}

}
