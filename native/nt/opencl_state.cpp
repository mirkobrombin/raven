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
