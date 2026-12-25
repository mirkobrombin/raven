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

// The extensions without those that need the drawing libraries of Windows or functions this library does not have.
std::vector<uint8_t> extensions(std::string_view text)
{
	static constexpr std::string_view left_out[]{"_gl_", "_d3d", "_dx9", "_egl", "command_buffer", "external", "terminate_context", "create_command_queue",
		"suggested_local", "unified_shared_memory", "va_api", "accelerator", "simultaneous_sharing", "_svm", "_icd", "_il_program", "p2p"};
	std::string kept;
	while (!text.empty()) {
		const auto name = text.substr(0, text.find(' '));
		text.remove_prefix(std::min(text.size(), name.size() + 1));
		if (!name.empty() && name.front() && std::none_of(std::begin(left_out), std::end(left_out), [&](std::string_view part) { return name.find(part) != name.npos; }))
			kept += std::string(kept.empty() ? "" : " ") + std::string(name.substr(0, name.find('\0')));
	}
	return {kept.c_str(), kept.c_str() + kept.size() + 1};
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
