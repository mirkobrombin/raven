#include "kernel_context.h"
#include "text.h"

#include <algorithm>
#include <array>
#include <map>
#include <memory>
#include <mutex>

// Software restriction policies (Safer): no rule is set on this system, so every program runs with the rights of its user.

namespace raven {

namespace {

constexpr uint32_t error_invalid_handle = 6, error_invalid_parameter = 87, error_insufficient_buffer = 122, error_not_found = 1168;
constexpr uint32_t disallowed = 0, untrusted = 0x1000, constrained = 0x10000, normal_user = 0x20000, fully_trusted = 0x40000;

struct Levels {
	std::mutex lock;
	uint64_t next = 0x5afe0010;
	std::map<uint64_t, std::array<uint32_t, 2>> open;
	uint64_t add(uint32_t level, uint32_t scope)
	{
		const std::lock_guard guard(lock);
		const auto handle = next;
		next += 16;
		open[handle] = {level, scope};
		return handle;
	}
	std::optional<std::array<uint32_t, 2>> find(uint64_t handle)
	{
		const std::lock_guard guard(lock);
		const auto found = open.find(handle);
		return found == open.end() ? std::nullopt : std::optional(found->second);
	}
};

// Answers numbers into a buffer whose size the caller tells, with the bytes they take.
void answer(ApiCall &call, std::span<const uint32_t> values, uint64_t buffer, uint32_t size, uint64_t needed)
{
	const auto bytes = uint32_t(values.size() * 4);
	if (needed)
		call.store<uint32_t>(needed, bytes);
	if (!buffer || size < bytes) {
		call.fail(error_insufficient_buffer);
		return;
	}
	for (size_t i = 0; i < values.size(); ++i)
		call.store<uint32_t>(buffer + i * 4, values[i]);
	call.ret(1);
}

}
