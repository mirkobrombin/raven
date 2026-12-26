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

void register_safer_api(ApiRegistry &registry, KernelContext &)
{
	const auto levels = std::make_shared<Levels>();
	// SaferCreateLevel(scope, level, flags, handle, reserved)
	registry.add("SaferCreateLevel", 5, [levels](ApiCall &call) {
		const uint32_t scope = call.u32(0), level = call.u32(1);
		if (!call[3] || (scope != 1 && scope != 2)) {
			call.fail(error_invalid_parameter);
			return;
		}
		if (level != disallowed && level != untrusted && level != constrained && level != normal_user && level != fully_trusted) {
			call.fail(error_not_found);
			return;
		}
		call.store_pointer(call[3], levels->add(level, scope));
		call.ret(1);
	});
	registry.add("SaferCloseLevel", 1, [levels](ApiCall &call) {
		const std::lock_guard guard(levels->lock);
		if (levels->open.erase(call[0]))
			call.ret(1);
		else
			call.fail(error_invalid_handle);
	});
	// SaferIdentifyLevel(count, properties, handle, reserved): the default level, as no rule names a program.
	registry.add("SaferIdentifyLevel", 4, [levels](ApiCall &call) {
		if (!call[2]) {
			call.fail(error_invalid_parameter);
			return;
		}
		call.store_pointer(call[2], levels->add(fully_trusted, 1));
		call.ret(1);
	});
	registry.add("SaferGetLevelInformation", 5, [levels](ApiCall &call) {
		constexpr uint32_t level_id = 1, scope_id = 2;
		const auto level = levels->find(call[0]);
		if (!level) {
			call.fail(error_invalid_handle);
			return;
		}
		if (call.u32(1) != level_id && call.u32(1) != scope_id) {
			call.fail(call.u32(1) ? error_not_found : error_invalid_parameter);
			return;
		}
		const uint32_t value[] = {(*level)[call.u32(1) == scope_id]};
		answer(call, value, call[2], call.u32(3), call[4]);
	});
	registry.add("SaferSetLevelInformation", 4, [levels](ApiCall &call) { call.fail(levels->find(call[0]) ? 5 : error_invalid_handle); });
	// SaferGetPolicyInformation(scope, class, size, buffer, needed, reserved): the levels there are, whether libraries are checked, the
	// default level, whether the user's rules count beside the machine's, and whom the policy leaves out.
	registry.add("SaferGetPolicyInformation", 6, [](ApiCall &call) {
		static constexpr uint32_t known[] = {disallowed, normal_user, fully_trusted}, nothing[] = {0}, trusted[] = {fully_trusted}, yes[] = {1};
		static constexpr std::span<const uint32_t> classes[] = {known, nothing, trusted, yes, nothing};
		const uint32_t scope = call.u32(0), index = call.u32(1);
		if ((scope != 1 && scope != 2) || !index || index > std::size(classes)) {
			call.fail(error_invalid_parameter);
			return;
		}
		answer(call, classes[index - 1], call[3], call.u32(2), call[4]);
	});
	// SaferComputeTokenFromLevel(level, token, result, flags, reserved): a token with fewer privileges for a level below the user's own.
	registry.add("SaferComputeTokenFromLevel", 5, [levels, &registry](ApiCall &call) {
		constexpr uint32_t null_if_equal = 1, compare_only = 2, make_inert = 4, want_flags = 8, all_access = 0xf01ff, no_privileges = 1;
		const auto level = levels->find(call[0]);
		if (!level || !call[2] || (call.u32(3) & ~(null_if_equal | compare_only | make_inert | want_flags))) {
			call.fail(level ? error_invalid_parameter : error_invalid_handle);
			return;
		}
		const bool equal = (*level)[0] == fully_trusted;
		if (call.u32(3) & compare_only) {
			call.store<uint32_t>(call[2], equal ? 0 : 0xffffffff);
			call.ret(1);
			return;
		}
		if (equal && (call.u32(3) & null_if_equal)) {
			call.store_pointer(call[2], 0);
			call.ret(1);
			return;
		}
		const auto run = [&](std::string_view name, std::vector<uint64_t> words) {
			auto part = call.with(std::move(words));
			registry.handler(name)(part);
			return part.result;
		};
		uint64_t source = call[1];
		if (!source) {
			const auto place = call.lend(std::vector<uint8_t>(8));
			if (!run("OpenProcessToken", {UINT64_MAX, all_access, place})) {
				call.ret(0);
				return;
			}
			source = call.load_pointer(place);
		}
		const auto made = equal ? run("DuplicateTokenEx", {source, 0, 0, 2, 1, call[2]}) : run("CreateRestrictedToken", {source, no_privileges, 0, 0, 0, 0, 0, 0, call[2]});
		if (!call[1])
			run("CloseHandle", {source});
		call.ret(made);
	});
	// SaferiIsExecutableFileType(path, whether the shell starts it): the shell itself knows a program by its .exe.
	registry.add("SaferiIsExecutableFileType", 2, [](ApiCall &call) {
		static constexpr std::u16string_view types[] = {u"ade", u"adp", u"bas", u"bat", u"chm", u"cmd", u"com", u"cpl", u"crt", u"exe", u"hlp", u"hta", u"inf", u"ins",
			u"isp", u"lnk", u"mdb", u"mde", u"msc", u"msi", u"msp", u"mst", u"ocx", u"pcd", u"pif", u"reg", u"scr", u"shs", u"url", u"vb", u"wsc"};
		const auto path = call[0] ? call.wide(call[0]) : std::u16string();
		const auto dot = path.find_last_of(u"./\\");
		const auto type = dot != path.npos && path[dot] == u'.' ? path.substr(dot + 1) : std::u16string();
		const bool known = std::any_of(std::begin(types), std::end(types), [&](const auto &item) { return equal_fold(item, type); });
		if (known && !(call.u32(1) && equal_fold(type, u"exe")))
			call.ret(1);
		else
			call.fail(error_not_found);
	});
}

}
