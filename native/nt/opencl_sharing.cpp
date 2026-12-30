#include "opencl.h"

#include <algorithm>
#include <cstring>

// The host's side of cl_khr_d3d10_sharing and cl_khr_d3d11_sharing: it remembers what the program shares, and answers for it. The
// functions of the extensions themselves run in the program, in raven-clinterop.dll.

namespace raven::opencl {

namespace {

constexpr std::string_view functions[]{"clCreateFromD3D10BufferKHR", "clCreateFromD3D10Texture2DKHR", "clCreateFromD3D10Texture3DKHR",
	"clCreateFromD3D11BufferKHR", "clCreateFromD3D11Texture2DKHR", "clCreateFromD3D11Texture3DKHR", "clEnqueueAcquireD3D10ObjectsKHR",
	"clEnqueueAcquireD3D11ObjectsKHR", "clEnqueueReleaseD3D10ObjectsKHR", "clEnqueueReleaseD3D11ObjectsKHR", "clGetDeviceIDsFromD3D10KHR",
	"clGetDeviceIDsFromD3D11KHR"};

template<typename T> std::vector<uint8_t> bytes_of(const T &value, size_t size = sizeof(T))
{
	const auto *const start = reinterpret_cast<const uint8_t *>(&value);
	return {start, start + size};
}

}

bool shares_by_name(std::string_view name)
{
	return std::binary_search(std::begin(functions), std::end(functions), name);
}

std::optional<Shared> State::shares(Kind kind, uint64_t host)
{
	std::lock_guard guard(lock);
	const auto found = shared.find({kind, host});
	return found == shared.end() ? std::nullopt : std::optional(found->second);
}

bool State::count_shared(Kind kind, uint64_t host, bool more)
{
	std::lock_guard guard(lock);
	const auto found = shared.find({kind, host});
	if (found == shared.end())
		return false;
	found->second.holds += more ? 1 : -1;
	if (found->second.holds)
		return false;
	shared.erase(found);
	return true;
}

uint32_t State::share(std::string_view function, std::vector<uint64_t> arguments)
{
	const auto address = sharing.find(context.process, context.modules, context.call, function);
	return address ? uint32_t(context.call(address, arguments).value) : uint32_t(invalid_operation);
}

void made_context(Parameters &given, uint64_t context, const Shared &with, uint64_t error_at, int32_t error)
{
	auto &state = given.state;
	if (!error && context && with.resource) {
		error = int32_t(state.share("RavenShareContext", {state.handles.give(context, Kind::context), with.version, with.resource}));
		if (error) {
			state.handles.forget(context, Kind::context);
			state.library.status("clReleaseContext", context);
		} else {
			std::lock_guard guard(state.lock);
			state.shared[{Kind::context, context}] = with;
		}
	}
	given.made(context, Kind::context, error_at, error);
}
