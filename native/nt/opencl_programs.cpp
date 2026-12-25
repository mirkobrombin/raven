#include "opencl.h"

#include <algorithm>

namespace raven::opencl {

namespace {

// The properties of a context: names and values as wide as a pointer, up to a zero.
std::vector<uint64_t> context_properties(Parameters &given, uint64_t list)
{
	constexpr uint64_t platform = 0x1084;
	std::vector<uint64_t> properties;
	for (uint64_t place = list; place && properties.size() < 32; place += 2 * given.width) {
		const auto name = given.call.load_pointer(place);
		properties.push_back(name);
		if (!name)
			break;
		auto value = given.call.load_pointer(place + given.width);
		if (name == platform) {
			const auto host = given.state.handles.take(value, Kind::platform);
			if (!host)
				given.refuse(invalid_platform);
			value = host.value_or(0);
		} else if (name != 0x1085) {
			// Contexts shared with the drawing libraries of Windows.
			given.refuse(invalid_operation);
		}
		properties.push_back(value);
	}
	return properties;
}

// The function a program gives a context hears of nothing, as the host tells of errors on threads of its own.
void create_context(Parameters &given)
{
	const auto list = given.pointer();
	const auto count = given.number();
	const auto devices = given.objects(count, Kind::device, invalid_value);
	given.pointer();
	given.pointer();
	const auto error_at = given.pointer();
	const auto properties = context_properties(given, list);
	int32_t error = given.refused;
	const auto context = error ? 0 : given.state.library.make("clCreateContext", error, list ? at(properties.data()) : 0, count, at(devices.data()), 0, 0);
	given.made(context, Kind::context, error_at, error);
}

void create_context_from_type(Parameters &given)
{
	const auto list = given.pointer();
	const auto type = given.wide();
	given.pointer();
	given.pointer();
	const auto error_at = given.pointer();
	const auto properties = context_properties(given, list);
	int32_t error = given.refused;
	const auto context = error ? 0 : given.state.library.make("clCreateContextFromType", error, list ? at(properties.data()) : 0, type, 0, 0);
	given.made(context, Kind::context, error_at, error);
}

void create_from_source(Parameters &given)
{
	const auto context = given.object(Kind::context);
	const auto count = given.number();
	const auto strings = given.pointer(), lengths = given.pointer(), error_at = given.pointer();
	std::string text;
	if (!count || !strings)
		given.refuse(invalid_value);
	for (uint32_t index = 0; !given.refused && index < count; ++index) {
		const auto part = given.call.load_pointer(strings + index * given.width);
		const auto length = lengths ? given.call.load_pointer(lengths + index * given.width) : 0;
		if (!part) {
			given.refuse(invalid_value);
		} else if (length) {
			const auto bytes = given.call.read(part, length);
			text.append(bytes.begin(), bytes.end());
		} else {
			text += given.call.narrow(part, size_t(1) << 26);
		}
	}
	int32_t error = given.refused;
	const char *const start = text.data();
	const uint64_t size = text.size();
	const auto program = error ? 0 : given.state.library.make("clCreateProgramWithSource", error, context, 1, at(&start), at(&size));
	given.made(program, Kind::program, error_at, error);
}
