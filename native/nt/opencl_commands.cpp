#include "opencl.h"

namespace raven::opencl {

namespace {

// Ends a command that no memory of the program goes with.
template<typename... Words> void enqueue(Parameters &given, const char *name, const std::vector<uint64_t> &list, uint64_t event_at, Words... words)
{
	uint64_t event = 0;
	if (given.refused)
		return given.done(given.refused);
	const auto error = given.state.library.status(name, words..., list.size(), list.empty() ? 0 : at(list.data()), event_at ? at(&event) : 0);
	if (!error)
		given.store_object(event_at, event, Kind::event);
	given.done(error);
}

void run_kernel(Parameters &given)
{
	const auto queue = given.object(Kind::queue), kernel = given.object(Kind::kernel);
	const auto dimensions = given.number();
	const auto offset = given.sizes(dimensions, false), global = given.sizes(dimensions, false), local = given.sizes(dimensions, false);
	const auto list = given.wait_list();
	const auto event_at = given.pointer();
	const auto data = [](const std::vector<uint64_t> &sizes) { return sizes.empty() ? 0 : at(sizes.data()); };
	enqueue(given, "clEnqueueNDRangeKernel", list, event_at, queue, kernel, dimensions, data(offset), data(global), data(local));
}

void run_task(Parameters &given)
{
	const auto queue = given.object(Kind::queue), kernel = given.object(Kind::kernel);
	const auto list = given.wait_list();
	const auto event_at = given.pointer();
	const uint64_t one = 1;
	enqueue(given, "clEnqueueNDRangeKernel", list, event_at, queue, kernel, 1, 0, at(&one), at(&one));
}

void fill_buffer(Parameters &given)
{
	const auto queue = given.object(Kind::queue), memory = given.object(Kind::memory);
	const auto pattern = given.pointer(), pattern_size = given.size(), offset = given.size(), size = given.size();
	const auto list = given.wait_list();
	const auto event_at = given.pointer();
	if (!pattern || !pattern_size || pattern_size > 128)
		given.refuse(invalid_value);
	const auto bytes = given.refused ? std::vector<uint8_t>() : given.call.read(pattern, pattern_size);
	enqueue(given, "clEnqueueFillBuffer", list, event_at, queue, memory, at(bytes.data()), pattern_size, offset, size);
}

void fill_image(Parameters &given)
{
	const auto queue = given.object(Kind::queue), image = given.object(Kind::memory);
	const auto color = given.pointer();
	const auto origin = given.sizes(3), region = given.sizes(3);
	const auto list = given.wait_list();
	const auto event_at = given.pointer();
	if (!color)
		given.refuse(invalid_value);
	const auto bytes = given.refused ? std::vector<uint8_t>() : given.call.read(color, 16);
	enqueue(given, "clEnqueueFillImage", list, event_at, queue, image, at(bytes.data()), at(origin.data()), at(region.data()));
}

void copy_buffer(Parameters &given)
{
	const auto queue = given.object(Kind::queue), from = given.object(Kind::memory), to = given.object(Kind::memory);
	const auto from_offset = given.size(), to_offset = given.size(), size = given.size();
	const auto list = given.wait_list();
	const auto event_at = given.pointer();
	enqueue(given, "clEnqueueCopyBuffer", list, event_at, queue, from, to, from_offset, to_offset, size);
}

void copy_box(Parameters &given)
{
	const auto queue = given.object(Kind::queue), from = given.object(Kind::memory), to = given.object(Kind::memory);
	const auto from_origin = given.sizes(3), to_origin = given.sizes(3), region = given.sizes(3);
	const auto from_row = given.size(), from_slice = given.size(), to_row = given.size(), to_slice = given.size();
	const auto list = given.wait_list();
	const auto event_at = given.pointer();
	enqueue(given, "clEnqueueCopyBufferRect", list, event_at, queue, from, to, at(from_origin.data()), at(to_origin.data()), at(region.data()), from_row, from_slice,
		to_row, to_slice);
}

void copy_image(Parameters &given)
{
	const auto queue = given.object(Kind::queue), from = given.object(Kind::memory), to = given.object(Kind::memory);
	const auto from_origin = given.sizes(3), to_origin = given.sizes(3), region = given.sizes(3);
	const auto list = given.wait_list();
	const auto event_at = given.pointer();
	enqueue(given, "clEnqueueCopyImage", list, event_at, queue, from, to, at(from_origin.data()), at(to_origin.data()), at(region.data()));
}
