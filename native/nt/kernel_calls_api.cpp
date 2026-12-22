#include "file_objects.h"
#include "kernel_context.h"
#include "text.h"
#include "threads.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

// The calls of kernel32 that stand on other calls, and those about things this system does not have or keeps to itself.

namespace raven {

namespace {

constexpr uint32_t error_access_denied = 5, error_invalid_handle = 6, error_not_supported = 50, error_invalid_parameter = 87, error_not_found = 1168,
	error_privilege_not_held = 1314;

uint32_t processor_count() { return uint32_t(std::clamp(::sysconf(_SC_NPROCESSORS_ONLN), 1L, 64L)); }

uint64_t processor_mask()
{
	const uint32_t count = processor_count();
	return count == 64 ? UINT64_MAX : (uint64_t(1) << count) - 1;
}

}

static void register_file_calls(ApiRegistry &registry, KernelContext &context)
{
	// The answer of another call with these arguments.
	const auto ask = [&registry](ApiCall &call, const char *name, std::vector<uint64_t> words) {
		auto inner = call.with(std::move(words));
		registry.find(name)->second(inner);
		return inner.result;
	};
	// CopyFile2(from, to, parameters) answers an HRESULT. Its progress routine has a form of its own and is not called.
	registry.add("CopyFile2", 3, [ask](ApiCall &call) {
		const uint32_t flags = call[2] ? call.load<uint32_t>(call[2] + 4) : 0;
		const uint64_t cancel = call[2] ? call.load_pointer(call[2] + 8) : 0;
		call.ret(ask(call, "CopyFileExW", {call[0], call[1], 0, 0, cancel, flags & 0xffff}) ? 0 : 0x80070000U | (call.last_error() & 0xffff));
	});
	// The attributes of the folder taken as the model are the ones every new folder gets here.
	registry.add("CreateDirectoryExW", 3, [ask](ApiCall &call) { call.ret(ask(call, "CreateDirectoryW", {call[1], call[2]})); });
	registry.add("CreateDirectoryExA", 3, [ask](ApiCall &call) { call.ret(ask(call, "CreateDirectoryA", {call[1], call[2]})); });
	// Opens a file for its properties or its first bytes, runs the work on the descriptor and closes it again.
	const auto with_file = [ask, &context](ApiCall &call, bool wide, uint32_t access, auto &&work) {
		const uint64_t handle = ask(call, wide ? "CreateFileW" : "CreateFileA", {call[0], access, 7, 0, 3, 0x02000000, 0});
		const auto file = context.objects.object_as<FileObject>(handle);
		if (!file)
			return false;
		work(file->descriptor);
		context.objects.close(handle);
		return true;
	};
