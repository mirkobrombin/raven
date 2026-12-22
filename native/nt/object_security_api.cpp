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
