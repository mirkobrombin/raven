#include "opencl.h"

#include <algorithm>
#include <cstring>

// The host's side of cl_khr_d3d10_sharing, cl_khr_d3d11_sharing and cl_khr_gl_sharing: it remembers what the program shares, and answers for it. The
// functions of the extensions themselves run in the program, in raven-clinterop.dll.

namespace raven::opencl {

namespace {

constexpr std::string_view functions[]{"clCreateFromD3D10BufferKHR", "clCreateFromD3D10Texture2DKHR", "clCreateFromD3D10Texture3DKHR",
	"clCreateFromD3D11BufferKHR", "clCreateFromD3D11Texture2DKHR", "clCreateFromD3D11Texture3DKHR", "clEnqueueAcquireD3D10ObjectsKHR",
	"clEnqueueAcquireD3D11ObjectsKHR", "clEnqueueReleaseD3D10ObjectsKHR", "clEnqueueReleaseD3D11ObjectsKHR", "clGetDeviceIDsFromD3D10KHR",
	"clGetDeviceIDsFromD3D11KHR", "clGetGLContextInfoKHR"};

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

uint64_t State::share(std::string_view function, std::vector<uint64_t> arguments)
{
	const auto address = sharing.find(context.process, context.modules, context.call, function);
	return address ? context.call(address, arguments).value : uint32_t(invalid_operation);
}

void made_context(Parameters &given, uint64_t context, const Shared &with, uint64_t error_at, int32_t error)
{
	auto &state = given.state;
	if (!error && context && with.resource) {
		error = int32_t(state.share("RavenShareContext", {state.handles.give(context, Kind::context), with.version, with.resource, with.surface}));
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

bool answer_shared(Parameters &given, Kind kind, uint64_t object, uint32_t what, std::vector<uint8_t> &bytes, int32_t &error)
{
	constexpr uint32_t resources[]{0x4015, 0x401e}, parts[]{0x4016, 0x401f}, prefers_shared[]{0x402c, 0x402d}, command_type = 0x11d1;
	const auto among = [what](const uint32_t (&list)[2]) { return what == list[0] || what == list[1]; };
	if (kind == Kind::event && what == command_type) {
		std::lock_guard guard(given.state.lock);
		const auto label = given.state.labels.find(object);
		if (label == given.state.labels.end())
			return false;
		bytes = bytes_of(label->second);
		return true;
	}
	// Resources of either kind pass through the same copy.
	if (kind == Kind::context && among(prefers_shared)) {
		bytes = bytes_of(uint32_t(0));
		return true;
	}
	if (kind != Kind::memory || (!among(resources) && !among(parts)))
		return false;
	const uint32_t version = what == resources[0] || what == parts[0] ? 10 : 11;
	const auto found = given.state.shares(kind, object);
	if (!found || found->version != version)
		error = version == 10 ? -1003 : -1007;  // CL_INVALID_D3D10_RESOURCE_KHR, CL_INVALID_D3D11_RESOURCE_KHR
	else
		bytes = among(parts) ? bytes_of(found->part) : bytes_of(found->resource, given.width);
	return true;
}

void add_sharing(const Adder &add)
{
	// The functions of cl_khr_gl_sharing are the library's own: the words of each go to the component's as they are.
	static constexpr struct {
		std::string_view name;
		uint32_t parameters, wide;
	} drawn[]{{"clCreateFromGLBuffer", 4, 1}, {"clCreateFromGLRenderbuffer", 4, 1}, {"clCreateFromGLTexture", 6, 1}, {"clCreateFromGLTexture2D", 6, 1},
		{"clCreateFromGLTexture3D", 6, 1}, {"clEnqueueAcquireGLObjects", 6, 0}, {"clEnqueueReleaseGLObjects", 6, 0}, {"clGetGLObjectInfo", 3, 0},
		{"clGetGLTextureInfo", 5, 0}};
	for (const auto &one : drawn)
		add(one.name, one.parameters, one.wide, [&one](Parameters &given) {
			std::vector<uint64_t> words;
			for (uint32_t index = 0; index < one.parameters + (given.width == 4 ? one.wide : 0); ++index)
				words.push_back(given.call[index]);
			given.call.ret(given.state.share(one.name, std::move(words)));
		});
	add.registry.add("RavenComputeShare", 4, [state = add.state](ApiCall &call) {
		if (const auto memory = state->handles.take(call[0], Kind::memory)) {
			std::lock_guard guard(state->lock);
			state->shared[{Kind::memory, *memory}] = {call[1], call.u32(2), call.u32(3)};
		}
		call.ret(0);
	});
	add.registry.add("RavenComputeLabel", 2, [state = add.state](ApiCall &call) {
		if (const auto event = state->handles.take(call[0], Kind::event)) {
			std::lock_guard guard(state->lock);
			state->labels[*event] = call.u32(1);
		}
		call.ret(0);
	});
}

}
