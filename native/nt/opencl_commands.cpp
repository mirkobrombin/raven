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

void image_to_buffer(Parameters &given)
{
	const auto queue = given.object(Kind::queue), image = given.object(Kind::memory), buffer = given.object(Kind::memory);
	const auto origin = given.sizes(3), region = given.sizes(3);
	const auto offset = given.size();
	const auto list = given.wait_list();
	const auto event_at = given.pointer();
	enqueue(given, "clEnqueueCopyImageToBuffer", list, event_at, queue, image, buffer, at(origin.data()), at(region.data()), offset);
}

void buffer_to_image(Parameters &given)
{
	const auto queue = given.object(Kind::queue), buffer = given.object(Kind::memory), image = given.object(Kind::memory);
	const auto offset = given.size();
	const auto origin = given.sizes(3), region = given.sizes(3);
	const auto list = given.wait_list();
	const auto event_at = given.pointer();
	enqueue(given, "clEnqueueCopyBufferToImage", list, event_at, queue, buffer, image, offset, at(origin.data()), at(region.data()));
}

void migrate(Parameters &given)
{
	const auto queue = given.object(Kind::queue);
	const auto count = given.number();
	const auto objects = given.objects(count, Kind::memory, invalid_value);
	const auto flags = given.wide();
	const auto list = given.wait_list();
	const auto event_at = given.pointer();
	enqueue(given, "clEnqueueMigrateMemObjects", list, event_at, queue, count, at(objects.data()), flags);
}

void mark(Parameters &given, const char *name)
{
	const auto queue = given.object(Kind::queue);
	const auto list = given.wait_list();
	const auto event_at = given.pointer();
	enqueue(given, name, list, event_at, queue);
}

void wait_for_events(Parameters &given)
{
	const auto count = given.number();
	const auto list = given.objects(count, Kind::event, invalid_event);
	if (given.refused || !count)
		return given.done(given.refused ? given.refused : invalid_value);
	given.done(given.state.wait(given.call, list));
}

void finish(Parameters &given)
{
	auto &state = given.state;
	const auto queue = given.object(Kind::queue);
	if (given.refused)
		return given.done(given.refused);
	const auto error = state.aside([&state, queue] { return state.library.status("clFinish", queue); });
	state.settle(given.call);
	given.done(error);
}

void create_queue(Parameters &given)
{
	const auto context = given.object(Kind::context), device = given.object(Kind::device);
	const auto properties = given.wide();
	const auto error_at = given.pointer();
	int32_t error = given.refused;
	const auto queue = error ? 0 : given.state.library.make("clCreateCommandQueue", error, context, device, properties);
	given.made(queue, Kind::queue, error_at, error);
}

void create_queue_with_properties(Parameters &given)
{
	const auto context = given.object(Kind::context), device = given.object(Kind::device);
	const auto properties = given.pointer(), error_at = given.pointer();
	std::vector<uint64_t> list;
	// The names and values are of 64 bits in both widths.
	for (uint64_t place = properties; place && list.size() < 32; place += 16) {
		list.push_back(given.call.load<uint64_t>(place));
		if (!list.back())
			break;
		list.push_back(given.call.load<uint64_t>(place + 8));
	}
	int32_t error = given.refused;
	const auto queue = error ? 0 : given.state.library.make("clCreateCommandQueueWithProperties", error, context, device, properties ? at(list.data()) : 0);
	given.made(queue, Kind::queue, error_at, error);
}

// ---- what a program hears of an event ----

// Runs on a thread of the program: waits for the event, then calls the program's function.
void tell_event(State &state, ApiCall &call)
{
	constexpr uint32_t execution_status = 0x11d3;
	EventCallback one;
	{
		std::lock_guard guard(state.lock);
		const auto found = state.callbacks.find(call.u32(0));
		if (found == state.callbacks.end())
			return;
		one = found->second;
		state.callbacks.erase(found);
	}
	int32_t now = 0;
	const auto reached = [&] {
		state.library.status("clGetEventInfo", one.event, execution_status, sizeof now, at(&now), 0);
		return now <= one.wanted;
	};
	if (!one.wanted) {
		state.wait(call, {one.event});
		reached();
	} else if (!reached()) {
		HostWait waiting;
		state.context.threads.block(reached, std::nullopt);
	}
	state.settle(call);
	const uint64_t arguments[] = {one.guest_event, uint32_t(now < 0 ? now : one.wanted), one.user};
	const auto result = state.context.call(one.function, arguments);
	state.library.status("clReleaseEvent", one.event);
	if (result.stop != NativeStop::returned)
		throw result;
}

void listen(Parameters &given, const ApiRegistry &registry)
{
	constexpr uint32_t long_function = 0x10, submitted = 2;
	auto &state = given.state;
	const auto guest_event = given.call[0];
	const auto event = given.object(Kind::event);
	const auto wanted = given.number();
	const auto function = given.pointer(), user = given.pointer();
	if (!function || wanted > submitted || !event)
		given.refuse(event ? invalid_value : invalid_event);
	if (given.refused)
		return given.done(given.refused);
	state.library.status("clRetainEvent", event);
	uint32_t number = 0;
	{
		std::lock_guard guard(state.lock);
		number = ++state.last_callback;
		state.callbacks.emplace(number, EventCallback{event, guest_event, function, user, int32_t(wanted)});
	}
	auto start = given.call.with({state.context.modules.resolve(PEImport{"ravenhost.dll", "RavenComputeEvent", 0, false, 0}), number, long_function});
	registry.handler("QueueUserWorkItem")(start);
	if (start.result)
		return given.done(success);
	std::lock_guard guard(state.lock);
	state.callbacks.erase(number);
	state.library.status("clReleaseEvent", event);
	given.done(out_of_resources);
}

}

void add_commands(const Adder &add)
{
	add("clCreateCommandQueue", 4, 1, create_queue);
	add("clCreateCommandQueueWithProperties", 4, 0, create_queue_with_properties);
	add("clEnqueueNDRangeKernel", 9, 0, run_kernel);
	add("clEnqueueTask", 5, 0, run_task);
	add("clEnqueueFillBuffer", 9, 0, fill_buffer);
	add("clEnqueueFillImage", 8, 0, fill_image);
	add("clEnqueueCopyBuffer", 9, 0, copy_buffer);
	add("clEnqueueCopyBufferRect", 13, 0, copy_box);
	add("clEnqueueCopyImage", 9, 0, copy_image);
	add("clEnqueueCopyImageToBuffer", 9, 0, image_to_buffer);
	add("clEnqueueCopyBufferToImage", 9, 0, buffer_to_image);
	add("clEnqueueMigrateMemObjects", 7, 1, migrate);
	add("clEnqueueMarkerWithWaitList", 4, 0, [](Parameters &given) { mark(given, "clEnqueueMarkerWithWaitList"); });
	add("clEnqueueBarrierWithWaitList", 4, 0, [](Parameters &given) { mark(given, "clEnqueueBarrierWithWaitList"); });
	add("clEnqueueMarker", 2, 0, [](Parameters &given) {
		const auto queue = given.object(Kind::queue);
		const auto event_at = given.pointer();
		enqueue(given, "clEnqueueMarkerWithWaitList", {}, event_at, queue);
	});
	add("clEnqueueBarrier", 1, 0, [](Parameters &given) {
		const auto queue = given.object(Kind::queue);
		enqueue(given, "clEnqueueBarrierWithWaitList", {}, 0, queue);
	});
	add("clEnqueueWaitForEvents", 3, 0, [](Parameters &given) {
		const auto queue = given.object(Kind::queue);
		const auto list = given.wait_list();
		enqueue(given, "clEnqueueBarrierWithWaitList", list, 0, queue);
	});
	add("clWaitForEvents", 2, 0, wait_for_events);
	add("clFinish", 1, 0, finish);
	add("clFlush", 1, 0, [](Parameters &given) {
		const auto queue = given.object(Kind::queue);
		given.done(given.refused ? given.refused : given.state.library.status("clFlush", queue));
	});
	add("clCreateUserEvent", 2, 0, [](Parameters &given) {
		const auto context = given.object(Kind::context);
		const auto error_at = given.pointer();
		int32_t error = given.refused;
		const auto event = error ? 0 : given.state.library.make("clCreateUserEvent", error, context);
		given.made(event, Kind::event, error_at, error);
	});
	add("clSetUserEventStatus", 2, 0, [](Parameters &given) {
		const auto event = given.object(Kind::event);
		const auto status = given.number();
		given.done(given.refused ? given.refused : given.state.library.status("clSetUserEventStatus", event, int64_t(int32_t(status))));
	});
	add("clSetEventCallback", 4, 0, [&registry = add.registry](Parameters &given) { listen(given, registry); });
	add.registry.add("RavenComputeEvent", 1, [state = add.state](ApiCall &call) {
		call.ret(0);
		tell_event(*state, call);
	});
}

}
