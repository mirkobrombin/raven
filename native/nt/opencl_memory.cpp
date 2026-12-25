#include "opencl.h"

#include <algorithm>
#include <cstring>

namespace raven::opencl {

namespace {

constexpr uint64_t use_host_pointer = 8, copy_host_pointer = 32;
constexpr uint32_t array_of_lines = 0x10f5;

// The image description of OpenCL 1.2, as the host has it.
struct ImageDescription {
	uint32_t type = 0;
	uint64_t width = 0, height = 0, depth = 0, array = 0, row_pitch = 0, slice_pitch = 0;
	uint32_t levels = 0, samples = 0;
	uint64_t buffer = 0;
};

struct ImageFormat {
	uint32_t order = 0, type = 0;
};

uint64_t pixel_size(const ImageFormat &format)
{
	switch (format.type) {
	case 0x10d4: case 0x10d5: return 2;
	case 0x10d6: case 0x10e0: return 4;
	default: break;
	}
	const bool one = format.type == 0x10d0 || format.type == 0x10d2 || format.type == 0x10d7 || format.type == 0x10da,
		two = format.type == 0x10d1 || format.type == 0x10d3 || format.type == 0x10d8 || format.type == 0x10db || format.type == 0x10dd;
	const uint64_t channel = one ? 1 : two ? 2 : 4;
	switch (format.order) {
	case 0x10b2: case 0x10b3: case 0x10bb: case 0x10be: return 2 * channel;
	case 0x10b4: case 0x10bc: case 0x10bf: return 3 * channel;
	case 0x10b5: case 0x10b6: case 0x10b7: case 0x10c0: case 0x10c1: case 0x10c2: case 0x10c3: return 4 * channel;
	default: return channel;
	}
}

// Memory the program keeps itself is copied like memory it only gives the start of, and remembered for the mappings of the object.
uint64_t host_flags(uint64_t flags)
{
	return flags & use_host_pointer ? (flags & ~use_host_pointer) | copy_host_pointer : flags;
}

void remember(State &state, uint64_t flags, uint64_t memory, uint64_t given)
{
	if (!memory || !(flags & use_host_pointer))
		return;
	std::lock_guard guard(state.lock);
	state.host_pointers[memory] = given;
}

// The properties OpenCL 3 adds to buffers and images are those of its extensions, none of which a device is said to have.
void take_no_properties(Parameters &given)
{
	constexpr int32_t invalid_property = -64;
	const auto list = given.pointer();
	if (list && given.call.load<uint64_t>(list))
		given.refuse(invalid_property);
}

void create_buffer(Parameters &given, bool properties)
{
	auto &state = given.state;
	const auto context = given.object(Kind::context);
	if (properties)
		take_no_properties(given);
	const auto flags = given.wide();
	const auto size = given.size(), pointer = given.pointer(), error_at = given.pointer();
	if (!pointer != !(flags & (use_host_pointer | copy_host_pointer)))
		given.refuse(invalid_host_pointer);
	if (given.refused)
		return given.made(0, Kind::memory, error_at, given.refused);
	int32_t error = 0;
	const auto bytes = pointer ? given.call.read(pointer, size) : std::vector<uint8_t>();
	const auto memory = state.library.make("clCreateBuffer", error, context, host_flags(flags), size, pointer ? at(bytes.data()) : 0);
	remember(state, flags, memory, pointer);
	given.made(memory, Kind::memory, error_at, error);
}

void create_part(Parameters &given)
{
	constexpr uint32_t region = 0x1220;
	auto &state = given.state;
	const auto buffer = given.object(Kind::memory);
	const auto flags = given.wide();
	const auto kind = given.number();
	const auto about = given.pointer(), error_at = given.pointer();
	if (kind != region || !about)
		given.refuse(invalid_value);
	if (given.refused)
		return given.made(0, Kind::memory, error_at, given.refused);
	const uint64_t place[2] = {given.call.load_pointer(about), given.call.load_pointer(about + given.width)};
	int32_t error = 0;
	const auto memory = state.library.make("clCreateSubBuffer", error, buffer, flags, kind, at(place));
	{
		std::lock_guard guard(state.lock);
		const auto whole = state.host_pointers.find(buffer);
		if (memory && whole != state.host_pointers.end())
			state.host_pointers[memory] = whole->second + place[0];
	}
	given.made(memory, Kind::memory, error_at, error);
}

void make_image(Parameters &given, uint64_t context, uint64_t flags, uint64_t format_at, ImageDescription about, uint64_t pointer, uint64_t error_at)
{
	auto &state = given.state;
	if (!format_at)
		given.refuse(-39);  // CL_INVALID_IMAGE_FORMAT_DESCRIPTOR
	if (given.refused)
		return given.made(0, Kind::memory, error_at, given.refused);
	const auto format = given.call.load<ImageFormat>(format_at);
	std::vector<uint8_t> bytes;
	if (pointer && (flags & (use_host_pointer | copy_host_pointer))) {
		Shape shape;
		const bool lines = about.type == array_of_lines;
		shape.row = about.width * pixel_size(format);
		shape.rows = lines ? 1 : std::max<uint64_t>(1, about.height);
		shape.slices = std::max({uint64_t(1), about.depth, about.array});
		shape.row_pitch = about.row_pitch ? about.row_pitch : shape.row;
		shape.slice_pitch = about.slice_pitch ? about.slice_pitch : shape.row_pitch * shape.rows;
		bytes = state.gather(given.call, pointer, shape);
		// The host reads whole rows and slices.
		bytes.resize(shape.slice_pitch * shape.slices);
	}
	int32_t error = 0;
	const auto memory = state.library.make("clCreateImage", error, context, host_flags(flags), at(&format), at(&about), bytes.empty() ? 0 : at(bytes.data()));
	remember(state, flags, memory, pointer);
	given.made(memory, Kind::memory, error_at, error);
}

void create_image(Parameters &given, bool properties)
{
	const auto context = given.object(Kind::context);
	if (properties)
		take_no_properties(given);
	const auto flags = given.wide();
	const auto format_at = given.pointer(), about_at = given.pointer(), pointer = given.pointer(), error_at = given.pointer();
	ImageDescription about;
	if (!about_at) {
		given.refuse(-65);  // CL_INVALID_IMAGE_DESCRIPTOR
	} else {
		const auto field = [&](size_t index) { return given.call.load_pointer(about_at + given.width * index); };
		about = {given.call.load<uint32_t>(about_at), field(1), field(2), field(3), field(4), field(5), field(6),
			given.call.load<uint32_t>(about_at + given.width * 7), given.call.load<uint32_t>(about_at + given.width * 7 + 4), 0};
		if (const auto buffer = given.call.load_pointer(about_at + given.width * 7 + 8)) {
			const auto host = given.state.handles.take(buffer, Kind::memory);
			if (!host)
				given.refuse(invalid_memory);
			about.buffer = host.value_or(0);
		}
	}
	make_image(given, context, flags, format_at, about, pointer, error_at);
}

// clCreateImage2D and clCreateImage3D, of the versions before clCreateImage.
void create_old_image(Parameters &given, bool deep)
{
	constexpr uint32_t plane = 0x10f1, volume = 0x10f2;
	ImageDescription about;
	const auto context = given.object(Kind::context);
	const auto flags = given.wide();
	const auto format_at = given.pointer();
	about.type = deep ? volume : plane;
	about.width = given.size();
	about.height = given.size();
	about.depth = deep ? given.size() : 0;
	about.row_pitch = given.size();
	about.slice_pitch = deep ? given.size() : 0;
	const auto pointer = given.pointer(), error_at = given.pointer();
	make_image(given, context, flags, format_at, about, pointer, error_at);
}

void create_sampler(Parameters &given)
{
	const auto context = given.object(Kind::context);
	const auto normalized = given.number(), addressing = given.number(), filter = given.number();
	const auto error_at = given.pointer();
	int32_t error = given.refused;
	const auto sampler = error ? 0 : given.state.library.make("clCreateSampler", error, context, normalized, addressing, filter);
	given.made(sampler, Kind::sampler, error_at, error);
}

void create_sampler_with_properties(Parameters &given)
{
	const auto context = given.object(Kind::context);
	const auto properties = given.pointer(), error_at = given.pointer();
	std::vector<uint64_t> list;
	for (uint64_t place = properties; place && list.size() < 32; place += 16) {
		list.push_back(given.call.load<uint64_t>(place));
		if (!list.back())
			break;
		list.push_back(given.call.load<uint64_t>(place + 8));
	}
	int32_t error = given.refused;
	const auto sampler = error ? 0 : given.state.library.make("clCreateSamplerWithProperties", error, context, properties ? at(list.data()) : 0);
	given.made(sampler, Kind::sampler, error_at, error);
}

void list_formats(Parameters &given)
{
	const auto context = given.object(Kind::context);
	const auto flags = given.wide();
	const auto type = given.number(), room = given.number();
	const auto list = given.pointer(), count = given.pointer();
	std::vector<ImageFormat> formats(list ? room : 0);
	uint32_t found = 0;
	if (given.refused)
		return given.done(given.refused);
	const auto error = given.state.library.status("clGetSupportedImageFormats", context, flags, type, formats.size(), formats.empty() ? 0 : at(formats.data()), at(&found));
	if (!error && list)
		given.call.write(list, std::span(reinterpret_cast<const uint8_t *>(formats.data()), std::min<size_t>(found, formats.size()) * sizeof(ImageFormat)));
	if (!error && count)
		given.call.store<uint32_t>(count, found);
	given.done(error);
}

// ---- moving bytes ----

// Ends a command that moves bytes: the copy stays until the event, and a call that blocks waits for it here.
void follow(Parameters &given, uint64_t queue, Transfer transfer, bool blocking, uint64_t event_at)
{
	auto &state = given.state;
	const auto event = transfer.event;
	if (event_at) {
		state.library.status("clRetainEvent", event);
		given.store_object(event_at, event, Kind::event);
	}
	if (blocking)
		state.library.status("clRetainEvent", event);
	{
		std::lock_guard guard(state.lock);
		state.transfers.push_back(std::move(transfer));
	}
	int32_t error = success;
	if (blocking) {
		state.library.status("clFlush", queue);
		error = state.wait(given.call, {event});
		state.library.status("clReleaseEvent", event);
	}
	given.done(error);
}

struct Moving {
	uint64_t queue = 0, memory = 0;
	bool blocking = false;
};

Moving begin_moving(Parameters &given)
{
	Moving moving;
	moving.queue = given.object(Kind::queue);
	moving.memory = given.object(Kind::memory);
	moving.blocking = given.number() != 0;
	return moving;
}

// The copy a command reads into or writes from. What an earlier command still reads into the same memory comes first.
Transfer prepared(Parameters &given, uint64_t pointer, const Shape &shape, bool reading)
{
	Transfer transfer;
	transfer.guest = pointer;
	transfer.shape = shape;
	transfer.to_guest = reading;
	if (reading) {
		transfer.bytes.resize(shape.extent());
	} else {
		given.state.settle_range(given.call, pointer, pointer + shape.extent());
		transfer.bytes = given.state.gather(given.call, pointer, shape);
	}
	return transfer;
}

void move_buffer(Parameters &given, bool reading)
{
	const auto moving = begin_moving(given);
	const auto offset = given.size(), size = given.size(), pointer = given.pointer();
	const auto list = given.wait_list();
	const auto event_at = given.pointer();
	if (!pointer)
		given.refuse(invalid_value);
	if (given.refused)
		return given.done(given.refused);
	auto transfer = prepared(given, pointer, {0, size, 1, size, 1, size}, reading);
	const auto error = given.state.library.status(reading ? "clEnqueueReadBuffer" : "clEnqueueWriteBuffer", moving.queue, moving.memory, 0, offset, size,
		at(transfer.bytes.data()), list.size(), list.empty() ? 0 : at(list.data()), at(&transfer.event));
	if (error)
		return given.done(error);
	follow(given, moving.queue, std::move(transfer), moving.blocking, event_at);
}

void move_box(Parameters &given, bool reading)
{
	const auto moving = begin_moving(given);
	const auto buffer_origin = given.sizes(3), host_origin = given.sizes(3), region = given.sizes(3);
	const auto buffer_row = given.size(), buffer_slice = given.size(), host_row = given.size(), host_slice = given.size(), pointer = given.pointer();
	const auto list = given.wait_list();
	const auto event_at = given.pointer();
	if (!pointer)
		given.refuse(invalid_value);
	if (given.refused)
		return given.done(given.refused);
	Shape shape{0, region[0], region[1], host_row ? host_row : region[0], region[2], 0};
	shape.slice_pitch = host_slice ? host_slice : shape.row_pitch * shape.rows;
	shape.offset = host_origin[2] * shape.slice_pitch + host_origin[1] * shape.row_pitch + host_origin[0];
	auto transfer = prepared(given, pointer, shape, reading);
	const auto error = given.state.library.status(reading ? "clEnqueueReadBufferRect" : "clEnqueueWriteBufferRect", moving.queue, moving.memory, 0,
		at(buffer_origin.data()), at(host_origin.data()), at(region.data()), buffer_row, buffer_slice, shape.row_pitch, shape.slice_pitch,
		at(transfer.bytes.data()), list.size(), list.empty() ? 0 : at(list.data()), at(&transfer.event));
	if (error)
		return given.done(error);
	follow(given, moving.queue, std::move(transfer), moving.blocking, event_at);
}

// The lines of a part of an image. In an array of lines the slices are the lines.
Shape image_shape(const State &state, uint64_t image, const std::vector<uint64_t> &region, uint64_t row_pitch, uint64_t slice_pitch)
{
	constexpr uint32_t type = 0x1100, element_size = 0x1111;
	const auto pixel = host_number<uint64_t>(state, "clGetImageInfo", image, element_size);
	Shape shape{0, region[0] * pixel, region[1], row_pitch ? row_pitch : region[0] * pixel, region[2], 0};
	shape.slice_pitch = slice_pitch ? slice_pitch : shape.row_pitch * shape.rows;
	if (host_number<uint32_t>(state, "clGetMemObjectInfo", image, type) == array_of_lines && slice_pitch)
		shape.row_pitch = slice_pitch;
	return shape;
}

void move_image(Parameters &given, bool reading)
{
	const auto moving = begin_moving(given);
	const auto origin = given.sizes(3), region = given.sizes(3);
	const auto row_pitch = given.size(), slice_pitch = given.size(), pointer = given.pointer();
	const auto list = given.wait_list();
	const auto event_at = given.pointer();
	if (!pointer || !moving.memory)
		given.refuse(moving.memory ? invalid_value : invalid_memory);
	if (given.refused)
		return given.done(given.refused);
	auto transfer = prepared(given, pointer, image_shape(given.state, moving.memory, region, row_pitch, slice_pitch), reading);
	const auto error = given.state.library.status(reading ? "clEnqueueReadImage" : "clEnqueueWriteImage", moving.queue, moving.memory, 0, at(origin.data()),
		at(region.data()), row_pitch, slice_pitch, at(transfer.bytes.data()), list.size(), list.empty() ? 0 : at(list.data()), at(&transfer.event));
	if (error)
		return given.done(error);
	follow(given, moving.queue, std::move(transfer), moving.blocking, event_at);
}

// ---- mappings ----

constexpr uint64_t map_read = 1, map_write = 2, map_write_whole = 4;

// Gives the program memory of its own for what the host mapped, or the memory it keeps for the object, filled once the command is done.
void hand_mapping(Parameters &given, const Moving &moving, uint64_t flags, void *mapped, Shape shape, uint64_t own_place, uint64_t event, uint64_t event_at,
	uint64_t error_at)
{
	auto &state = given.state;
	uint64_t pointer = 0;
	{
		std::lock_guard guard(state.lock);
		if (const auto kept = state.host_pointers.find(moving.memory); kept != state.host_pointers.end())
			pointer = kept->second + own_place;
	}
	const bool own = !pointer;
	if (own)
		pointer = state.context.allocator.allocate(shape.extent(), false);
	if (!pointer) {
		state.library.status("clEnqueueUnmapMemObject", moving.queue, moving.memory, at(mapped), 0, 0, 0);
		state.library.status("clReleaseEvent", event);
		given.store_error(error_at, out_of_resources);
		return given.call.ret(0);
	}
	Transfer transfer;
	transfer.event = event;
	transfer.mapped = static_cast<const uint8_t *>(mapped);
	transfer.guest = pointer;
	transfer.shape = shape;
	transfer.to_guest = (flags & (map_read | map_write)) && !(flags & map_write_whole);
	{
		std::lock_guard guard(state.lock);
		state.mappings.push_back({moving.memory, pointer, static_cast<uint8_t *>(mapped), shape, (flags & (map_write | map_write_whole)) != 0, own});
	}
	follow(given, moving.queue, std::move(transfer), moving.blocking, event_at);
	const auto error = int32_t(given.call.result);
	given.store_error(error_at, error);
	given.call.ret(error ? 0 : pointer);
}

void map_buffer(Parameters &given)
{
	const auto moving = begin_moving(given);
	const auto flags = given.wide();
	const auto offset = given.size(), size = given.size();
	const auto list = given.wait_list();
	const auto event_at = given.pointer(), error_at = given.pointer();
	int32_t error = given.refused;
	uint64_t event = 0;
	const auto mapped = error ? 0 : given.state.library.make("clEnqueueMapBuffer", error, moving.queue, moving.memory, 0, flags, offset, size, list.size(),
		list.empty() ? 0 : at(list.data()), at(&event));
	if (error || !mapped) {
		given.store_error(error_at, error);
		return given.call.ret(0);
	}
	hand_mapping(given, moving, flags, reinterpret_cast<void *>(mapped), {0, size, 1, size, 1, size}, offset, event, event_at, error_at);
}

void map_image(Parameters &given)
{
	const auto moving = begin_moving(given);
	const auto flags = given.wide();
	const auto origin = given.sizes(3), region = given.sizes(3);
	const auto row_at = given.pointer(), slice_at = given.pointer();
	const auto list = given.wait_list();
	const auto event_at = given.pointer(), error_at = given.pointer();
	uint64_t event = 0, row_pitch = 0, slice_pitch = 0;
	if (!row_at)
		given.refuse(invalid_value);
	int32_t error = given.refused;
	const auto mapped = error ? 0 : given.state.library.make("clEnqueueMapImage", error, moving.queue, moving.memory, 0, flags, at(origin.data()), at(region.data()),
		at(&row_pitch), at(&slice_pitch), list.size(), list.empty() ? 0 : at(list.data()), at(&event));
	if (error || !mapped) {
		given.store_error(error_at, error);
		return given.call.ret(0);
	}
	given.call.store_pointer(row_at, row_pitch);
	if (slice_at)
		given.call.store_pointer(slice_at, slice_pitch);
	const auto shape = image_shape(given.state, moving.memory, region, row_pitch, slice_pitch);
	const auto place = origin[2] * shape.slice_pitch + origin[1] * shape.row_pitch + (region[0] ? origin[0] * (shape.row / region[0]) : 0);
	hand_mapping(given, moving, flags, reinterpret_cast<void *>(mapped), shape, place, event, event_at, error_at);
}

void unmap(Parameters &given)
{
	auto &state = given.state;
	const auto queue = given.object(Kind::queue), memory = given.object(Kind::memory);
	const auto pointer = given.pointer();
	const auto list = given.wait_list();
	const auto event_at = given.pointer();
	if (given.refused)
		return given.done(given.refused);
	state.settle_range(given.call, pointer, pointer + 1);
	std::optional<Mapping> mapping;
	{
		std::lock_guard guard(state.lock);
		const auto found = std::find_if(state.mappings.begin(), state.mappings.end(), [&](const Mapping &one) { return one.memory == memory && one.guest == pointer; });
		if (found != state.mappings.end()) {
			mapping = *found;
			state.mappings.erase(found);
		}
	}
	if (!mapping)
		return given.done(invalid_value);
	if (mapping->written) {
		const auto bytes = state.gather(given.call, pointer, mapping->shape);
		const auto &shape = mapping->shape;
		for (uint64_t slice = 0; slice < shape.slices; ++slice)
			for (uint64_t row = 0; row < shape.rows; ++row) {
				const auto place = shape.offset + slice * shape.slice_pitch + row * shape.row_pitch;
				std::memcpy(mapping->host + place, bytes.data() + place, shape.row);
			}
	}
	uint64_t event = 0;
	const auto error = state.library.status("clEnqueueUnmapMemObject", queue, memory, at(mapping->host), list.size(), list.empty() ? 0 : at(list.data()),
		event_at ? at(&event) : 0);
	if (!error)
		given.store_object(event_at, event, Kind::event);
	if (mapping->own)
		state.context.allocator.release(pointer);
	given.done(error);
}

}

void add_memory(const Adder &add)
{
	add("clCreateBuffer", 5, 1, [](Parameters &given) { create_buffer(given, false); });
	add("clCreateBufferWithProperties", 6, 1, [](Parameters &given) { create_buffer(given, true); });
	add("clCreateSubBuffer", 5, 1, create_part);
	add("clCreateImage", 6, 1, [](Parameters &given) { create_image(given, false); });
	add("clCreateImageWithProperties", 7, 1, [](Parameters &given) { create_image(given, true); });
	add("clCreateImage2D", 8, 1, [](Parameters &given) { create_old_image(given, false); });
	add("clCreateImage3D", 10, 1, [](Parameters &given) { create_old_image(given, true); });
	add("clCreateSampler", 5, 0, create_sampler);
	add("clCreateSamplerWithProperties", 3, 0, create_sampler_with_properties);
	add("clGetSupportedImageFormats", 6, 1, list_formats);
	for (const bool reading : {true, false}) {
		add(reading ? "clEnqueueReadBuffer" : "clEnqueueWriteBuffer", 9, 0, [reading](Parameters &given) { move_buffer(given, reading); });
		add(reading ? "clEnqueueReadBufferRect" : "clEnqueueWriteBufferRect", 14, 0, [reading](Parameters &given) { move_box(given, reading); });
		add(reading ? "clEnqueueReadImage" : "clEnqueueWriteImage", 11, 0, [reading](Parameters &given) { move_image(given, reading); });
	}
	add("clEnqueueMapBuffer", 10, 1, map_buffer);
	add("clEnqueueMapImage", 12, 1, map_image);
	add("clEnqueueUnmapMemObject", 6, 0, unmap);
}

}
