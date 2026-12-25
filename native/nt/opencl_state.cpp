#include "opencl.h"

#include <algorithm>
#include <cstring>
#include <dlfcn.h>
#include <future>

namespace raven::opencl {

Library &Library::instance()
{
	static Library library;
	return library;
}

Library::Library() : handle(::dlopen("libOpenCL.so.1", RTLD_NOW | RTLD_LOCAL))
{
}

void *Library::symbol(const char *name) const
{
	return handle ? ::dlsym(handle, name) : nullptr;
}

uint64_t Handles::give(uint64_t host, Kind kind)
{
	constexpr uint64_t step = 16;
	if (!host)
		return 0;
	std::lock_guard guard(lock);
	const auto [found, fresh] = numbers.try_emplace({host, kind}, last + step);
	if (fresh) {
		last += step;
		entries.emplace(last, Entry{host, kind});
	}
	return found->second;
}

std::optional<uint64_t> Handles::take(uint64_t guest, Kind kind) const
{
	std::lock_guard guard(lock);
	const auto found = entries.find(guest);
	return found == entries.end() || found->second.kind != kind ? std::nullopt : std::optional(found->second.host);
}

std::optional<uint64_t> Handles::take_argument(uint64_t guest) const
{
	for (const auto kind : {Kind::memory, Kind::sampler, Kind::queue})
		if (const auto host = take(guest, kind))
			return host;
	return std::nullopt;
}

void Handles::forget(uint64_t host, Kind kind)
{
	std::lock_guard guard(lock);
	const auto found = numbers.find({host, kind});
	if (found == numbers.end())
		return;
	entries.erase(found->second);
	numbers.erase(found);
}

int32_t State::aside(std::function<int32_t()> work)
{
	auto result = std::async(std::launch::async, std::move(work));
	HostWait waiting;
	context.threads.block([&] { return result.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }, std::nullopt);
	return result.get();
}

std::vector<uint8_t> State::gather(ApiCall &call, uint64_t guest, const Shape &shape) const
{
	std::vector<uint8_t> bytes(shape.extent());
	if (bytes.empty())
		return bytes;
	for (uint64_t slice = 0; slice < shape.slices; ++slice)
		for (uint64_t row = 0; row < shape.rows; ++row) {
			const auto place = shape.offset + slice * shape.slice_pitch + row * shape.row_pitch;
			const auto line = call.read(guest + place, shape.row);
			std::copy(line.begin(), line.end(), bytes.begin() + ptrdiff_t(place));
		}
	return bytes;
}

void State::scatter(ApiCall &call, const Transfer &transfer) const
{
	const auto &shape = transfer.shape;
	const auto *const from = transfer.mapped ? transfer.mapped : transfer.bytes.data();
	if (!shape.extent())
		return;
	// Rows without gaps between them go at once.
	if (shape.row == shape.row_pitch && (shape.slices == 1 || shape.slice_pitch == shape.row_pitch * shape.rows)) {
		call.write(transfer.guest + shape.offset, std::span(from + shape.offset, shape.row * shape.rows * shape.slices));
		return;
	}
	for (uint64_t slice = 0; slice < shape.slices; ++slice)
		for (uint64_t row = 0; row < shape.rows; ++row) {
			const auto place = shape.offset + slice * shape.slice_pitch + row * shape.row_pitch;
			call.write(transfer.guest + place, std::span(from + place, shape.row));
		}
}

void State::settle(ApiCall &call)
{
	constexpr uint32_t execution_status = 0x11d3;
	std::vector<Transfer> through;
	{
		std::lock_guard guard(lock);
		for (auto item = transfers.begin(); item != transfers.end();) {
			int32_t now = 1;
			library.status("clGetEventInfo", item->event, execution_status, sizeof now, at(&now), 0);
			if (now > 0) {
				++item;
				continue;
			}
			// A command that failed read nothing.
			item->to_guest = item->to_guest && !now;
			through.push_back(std::move(*item));
			item = transfers.erase(item);
		}
	}
	for (const auto &transfer : through) {
		if (transfer.to_guest)
			scatter(call, transfer);
		library.status("clReleaseEvent", transfer.event);
	}
}

void State::settle_range(ApiCall &call, uint64_t from, uint64_t to)
{
	std::vector<uint64_t> events;
	{
		std::lock_guard guard(lock);
		for (const auto &transfer : transfers)
			if (transfer.to_guest && transfer.guest < to && transfer.guest + transfer.shape.extent() > from) {
				library.status("clRetainEvent", transfer.event);
				events.push_back(transfer.event);
			}
	}
	if (events.empty())
		return;
	wait(call, events);
	for (const auto event : events)
		library.status("clReleaseEvent", event);
}

int32_t State::wait(ApiCall &call, std::vector<uint64_t> events)
{
	const auto result = aside([this, events = std::move(events)] { return library.status("clWaitForEvents", events.size(), at(events.data())); });
	settle(call);
	return result;
}

static int32_t error_of(Kind kind)
{
	switch (kind) {
	case Kind::platform: return invalid_platform;
	case Kind::device: return invalid_device;
	case Kind::context: return invalid_context;
	case Kind::queue: return invalid_queue;
	case Kind::memory: return invalid_memory;
	case Kind::sampler: return invalid_sampler;
	case Kind::program: return invalid_program;
	case Kind::kernel: return invalid_kernel;
	case Kind::event: return invalid_event;
	}
	return invalid_value;
}

uint64_t Parameters::object(Kind kind)
{
	const uint64_t given = pointer();
	if (!given)
		return 0;
	const auto host = state.handles.take(given, kind);
	if (!host)
		refuse(error_of(kind));
	return host.value_or(0);
}

std::vector<uint64_t> Parameters::objects(uint64_t count, Kind kind, int32_t error)
{
	const uint64_t list = pointer();
	std::vector<uint64_t> found;
	if (!count != !list)
		refuse(error);
	if (list && !refused)
		for (uint64_t index = 0; index < count; ++index) {
			const auto host = state.handles.take(call.load_pointer(list + index * width), kind);
			if (!host)
				refuse(error);
			found.push_back(host.value_or(0));
		}
	return found;
}

std::vector<uint64_t> Parameters::wait_list()
{
	const uint32_t count = number();
	return objects(count, Kind::event, invalid_wait_list);
}

std::vector<uint64_t> Parameters::sizes(uint64_t count, bool needed)
{
	const uint64_t list = pointer();
	std::vector<uint64_t> values;
	if (!list && needed)
		refuse(invalid_value);
	if (list && count <= 16)
		for (uint64_t index = 0; index < count; ++index)
			values.push_back(call.load_pointer(list + index * width));
	return values;
}

void Parameters::made(uint64_t host, Kind kind, uint64_t error_at, int32_t error)
{
	store_error(error_at, error);
	call.ret(error ? 0 : state.handles.give(host, kind));
}

void Adder::operator()(std::string_view name, uint32_t parameters, uint32_t wide, Handler handler) const
{
	registry.add(name, parameters + wide, [state = state, handler = std::move(handler)](ApiCall &call) {
		if (state->library.there())
			state->settle(call);
		Parameters given(*state, call);
		handler(given);
	});
}

}
