#include "access_token.h"
#include "file_objects.h"
#include "kernel_context.h"
#include "text.h"

#include <algorithm>
#include <array>
#include <cstring>

// The security functions that carry whole descriptors: of files, of kernel objects and of the objects a program keeps for itself.

namespace raven {

namespace {

constexpr uint32_t error_invalid_handle = 6, error_not_enough_memory = 8, error_invalid_parameter = 87, error_insufficient_buffer = 122,
	error_none_mapped = 1332, error_invalid_acl = 1336, error_invalid_descriptor = 1338, error_non_domain_sid = 1257;
constexpr uint16_t dacl_present = 0x4, sacl_present = 0x10, self_relative = 0x8000;
constexpr uint32_t want_owner = 1, want_group = 2, want_dacl = 4, want_sacl = 8;
constexpr uint64_t current_process = UINT64_MAX, current_thread = UINT64_MAX - 1;

// Serves a call through another function of the registry.
uint64_t serve(const ApiRegistry &registry, ApiCall &call, std::string_view name, std::vector<uint64_t> arguments)
{
	auto inner = call.with(std::move(arguments));
	registry.find(name)->second(inner);
	return inner.result;
}

// A descriptor taken apart. A list that is present but holds no bytes is null, which leaves the object open to everyone.
struct Descriptor {
	uint16_t control = 0;
	std::vector<uint8_t> owner, group, sacl, dacl;

	std::vector<uint8_t> image(uint32_t wanted = 0xf) const
	{
		std::vector<uint8_t> bytes(20);
		bytes[0] = 1;
		uint16_t flags = uint16_t(control | self_relative);
		if (!(wanted & want_dacl))
			flags = uint16_t(flags & ~0x150c);
		if (!(wanted & want_sacl))
			flags = uint16_t(flags & ~0x2a30);
		std::memcpy(bytes.data() + 2, &flags, 2);
		const auto place = [&](size_t at, const std::vector<uint8_t> &part, uint32_t which) {
			if (!(wanted & which) || part.empty())
				return;
			const auto offset = uint32_t(bytes.size());
			std::memcpy(bytes.data() + at, &offset, 4);
			bytes.insert(bytes.end(), part.begin(), part.end());
			bytes.resize((bytes.size() + 3) / 4 * 4);
		};
		place(12, sacl, want_sacl);
		place(16, dacl, want_dacl);
		place(4, owner, want_owner);
		place(8, group, want_group);
		return bytes;
	}
};

std::vector<uint8_t> sid_at(ApiCall &call, uint64_t address)
{
	return address ? call.read(address, 8 + 4 * size_t(call.load<uint8_t>(address + 1))) : std::vector<uint8_t>();
}

std::vector<uint8_t> acl_at(ApiCall &call, uint64_t address)
{
	return address ? call.read(address, std::max<uint16_t>(call.load<uint16_t>(address + 2), 8)) : std::vector<uint8_t>();
}

// The descriptor at an address, absolute or self-relative.
std::optional<Descriptor> descriptor_at(ApiCall &call, uint64_t address)
{
	if (!address || call.load<uint8_t>(address) != 1)
		return std::nullopt;
	Descriptor found;
	found.control = call.load<uint16_t>(address + 2);
	const bool relative = found.control & self_relative;
	const size_t width = relative ? 4 : call.pointer_width(), first = width == 8 ? 8 : 4;
	const auto field = [&](size_t index) -> uint64_t {
		if (!relative)
			return call.load_pointer(address + first + index * width);
		const auto offset = call.load<uint32_t>(address + first + index * 4);
		return offset ? address + offset : 0;
	};
	found.owner = sid_at(call, field(0));
	found.group = sid_at(call, field(1));
	if (found.control & sacl_present)
		found.sacl = acl_at(call, field(2));
	if (found.control & dacl_present)
		found.dacl = acl_at(call, field(3));
	return found;
}

// What an object of the runtime answers: the account owns it, and its list is null.
Descriptor open_object()
{
	return {dacl_present, user_sid(), make_sid(5, {21, 1000, 1000, 1000, 513}), {}, {}};
}

// Hands a descriptor to a caller that learns the size it needs from a buffer that is too small.
void answer_descriptor(ApiCall &call, const std::vector<uint8_t> &bytes, uint64_t buffer, uint32_t size, uint64_t needed)
{
	if (needed)
		call.store<uint32_t>(needed, uint32_t(bytes.size()));
	if (!buffer || size < bytes.size()) {
		call.fail(error_insufficient_buffer);
		return;
	}
	call.write(buffer, bytes);
	call.ret(1);
}

}

void register_object_security_api(ApiRegistry &registry, KernelContext &context)
{
	auto &objects = context.objects;
	auto &allocator = context.allocator;
	const auto known = [&objects](uint64_t handle) { return handle == current_process || handle == current_thread || objects.object(handle); };
	for (const bool wide : {true, false})
		registry.add(wide ? "GetFileSecurityW" : "GetFileSecurityA", 5, [&registry, &allocator, wide](ApiCall &call) {
			constexpr uint32_t file_object = 1;
			const auto name = wide ? call.wide(call[0]) : from_ansi(call.narrow(call[0]), 1252);
			std::vector<uint8_t> text((name.size() + 1) * 2);
			std::memcpy(text.data(), name.data(), name.size() * 2);
			const auto block = call.lend(std::vector<uint8_t>(call.pointer_width()));
			if (const auto status = serve(registry, call, "GetNamedSecurityInfoW", {call.lend(std::move(text)), file_object, 0xf, 0, 0, 0, 0, block})) {
				call.fail(uint32_t(status));
				return;
			}
			const auto found = descriptor_at(call, call.load_pointer(block));
			allocator.release(call.load_pointer(block));
			answer_descriptor(call, found->image(call.u32(1)), call[2], call.u32(3), call[4]);
		});
	registry.add("GetKernelObjectSecurity", 5, [&registry, &allocator, &objects, known](ApiCall &call) {
		constexpr uint32_t file_object = 1;
		if (!known(call[0])) {
			call.fail(error_invalid_handle);
			return;
		}
		auto found = open_object();
		if (objects.object_as<FileObject>(call[0])) {
			const auto block = call.lend(std::vector<uint8_t>(call.pointer_width()));
			if (!serve(registry, call, "GetSecurityInfo", {call[0], file_object, 0xf, 0, 0, 0, 0, block})) {
				found = *descriptor_at(call, call.load_pointer(block));
				allocator.release(call.load_pointer(block));
			}
		}
		answer_descriptor(call, found.image(call.u32(1)), call[2], call.u32(3), call[4]);
	});
	// Objects keep no descriptor of their own, so a new one is accepted for any object that exists.
	registry.add("SetKernelObjectSecurity", 3, [known](ApiCall &call) {
		if (!known(call[0]))
			call.fail(error_invalid_handle);
		else if (!descriptor_at(call, call[2]))
			call.fail(error_invalid_descriptor);
		else
			call.ret(1);
	});
	// MakeAbsoluteSD(relative, absolute, size, dacl, size, sacl, size, owner, size, group, size): each part goes to a buffer of its own.
