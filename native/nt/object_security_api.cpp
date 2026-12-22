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
	registry.add("MakeAbsoluteSD", 11, [](ApiCall &call) {
		const auto found = descriptor_at(call, call[0]);
		if (!found || !(found->control & self_relative)) {
			call.fail(error_invalid_descriptor);
			return;
		}
		const size_t width = call.pointer_width(), first = width == 8 ? 8 : 4;
		const std::array<const std::vector<uint8_t> *, 4> parts{&found->dacl, &found->sacl, &found->owner, &found->group};
		std::array<size_t, 5> sizes{first + 4 * width};
		bool room = call[1] != 0;
		for (size_t index = 0; index < sizes.size(); ++index) {
			if (index)
				sizes[index] = parts[index - 1]->size();
			const auto place = call[2 + 2 * index];
			const uint32_t capacity = place ? call.load<uint32_t>(place) : 0;
			if (place)
				call.store<uint32_t>(place, uint32_t(sizes[index]));
			room = room && capacity >= sizes[index];
		}
		if (!room) {
			call.fail(error_insufficient_buffer);
			return;
		}
		std::vector<uint8_t> head(sizes[0]);
		head[0] = 1;
		const auto control = uint16_t(found->control & ~self_relative);
		std::memcpy(head.data() + 2, &control, 2);
		// The fields lie in the order owner, group, system list, list.
		static constexpr size_t fields[] = {3, 2, 0, 1};
		for (size_t index = 0; index < parts.size(); ++index)
			if (!parts[index]->empty()) {
				const uint64_t address = call[3 + 2 * index];
				call.write(address, *parts[index]);
				std::memcpy(head.data() + first + fields[index] * width, &address, width);
			}
		call.write(call[1], head);
		call.ret(1);
	});
	// The descriptor of an object a program keeps for itself: what its creator asks for, and what it leaves out as for the runtime's objects.
	const auto create = [&allocator](ApiCall &call) {
		auto made = open_object();
		if (const auto asked = call[1] ? descriptor_at(call, call[1]) : std::nullopt) {
			if (!asked->owner.empty())
				made.owner = asked->owner;
			if (!asked->group.empty())
				made.group = asked->group;
			made.control = uint16_t(asked->control | dacl_present);
			made.dacl = asked->dacl;
			made.sacl = asked->sacl;
		} else if (call[1]) {
			call.fail(error_invalid_descriptor);
			return;
		}
		const auto bytes = made.image();
		const auto block = allocator.allocate(bytes.size(), true);
		if (!block) {
			call.fail(error_not_enough_memory);
			return;
		}
		call.write(block, bytes);
		call.store_pointer(call[2], block);
		call.ret(1);
	};
	registry.add("CreatePrivateObjectSecurity", 6, create);
	registry.add("CreatePrivateObjectSecurityEx", 8, create);
	registry.add("DestroyPrivateObjectSecurity", 1, [&allocator](ApiCall &call) {
		if (const auto block = call.load_pointer(call[0]))
			allocator.release(block);
		call.store_pointer(call[0], 0);
		call.ret(1);
	});
	registry.add("GetPrivateObjectSecurity", 5, [](ApiCall &call) {
		if (const auto found = descriptor_at(call, call[0]))
			answer_descriptor(call, found->image(call.u32(1)), call[2], call.u32(3), call[4]);
		else
			call.fail(error_invalid_descriptor);
	});
	registry.add("AreAnyAccessesGranted", 2, [](ApiCall &call) { call.ret((call.u32(0) & call.u32(1)) != 0); });
	// No token here carries a list of restricting identifiers.
	registry.add("IsTokenRestricted", 1, [&objects](ApiCall &call) { call.fail(objects.object_as<AccessToken>(call[0]) ? 0 : error_invalid_handle); });
	// GetWindowsAccountDomainSid(account, domain, size): the domain is the account without its last number.
	registry.add("GetWindowsAccountDomainSid", 3, [](ApiCall &call) {
		auto sid = sid_at(call, call[0]);
		if (sid.size() < 24 || sid[7] != 5 || sid[8] != 21) {
			call.fail(error_non_domain_sid);
			return;
		}
		sid.resize(24);
		sid[1] = 4;
		const uint32_t capacity = call.load<uint32_t>(call[2]);
		call.store<uint32_t>(call[2], uint32_t(sid.size()));
		if (!call[1] || capacity < sid.size()) {
			call.fail(error_insufficient_buffer);
			return;
		}
		call.write(call[1], sid);
		call.ret(1);
	});
	registry.add("EqualDomainSid", 3, [](ApiCall &call) {
		const auto first = sid_at(call, call[0]), second = sid_at(call, call[1]);
		if (first.size() < 24 || second.size() < 24 || first[8] != 21 || second[8] != 21) {
			call.fail(error_non_domain_sid);
			return;
		}
		call.store<uint32_t>(call[2], std::equal(first.begin() + 8, first.begin() + 24, second.begin() + 8));
		call.ret(1);
	});
	// AddConditionalAce(list, revision, flags, type, mask, identifier, condition, size): an entry whose condition would need claims. No token
	// has any, so the entry is kept for whoever reads the list, with the condition as the text it was given.
	registry.add("AddConditionalAce", 8, [](ApiCall &call) {
		const auto sid = sid_at(call, call[5]);
		const auto condition = call[6] ? call.wide(call[6]) : std::u16string();
		auto list = call[0] ? call.read(call[0], 8) : std::vector<uint8_t>();
		if (sid.empty() || list.empty() || condition.empty()) {
			call.fail(list.empty() ? error_invalid_acl : error_invalid_parameter);
			return;
		}
		// The entry goes behind those there are; the list's own size is what the caller made room for.
		uint16_t capacity = 0, count = 0;
		std::memcpy(&capacity, list.data() + 2, 2);
		std::memcpy(&count, list.data() + 4, 2);
		size_t end = 8;
		for (uint16_t index = 0; index < count; ++index)
			end += call.load<uint16_t>(call[0] + end + 2);
		std::vector<uint8_t> entry(8);
		entry[0] = uint8_t(call.u32(3));
		entry[1] = uint8_t(call.u32(2));
		const uint32_t mask = call.u32(4);
		std::memcpy(entry.data() + 4, &mask, 4);
		entry.insert(entry.end(), sid.begin(), sid.end());
		entry.insert(entry.end(), {'a', 'r', 't', 'x'});
		entry.insert(entry.end(), reinterpret_cast<const uint8_t *>(condition.data()), reinterpret_cast<const uint8_t *>(condition.data() + condition.size()));
		entry.resize((entry.size() + 3) / 4 * 4);
		const auto size = uint16_t(entry.size());
		std::memcpy(entry.data() + 2, &size, 2);
		if (call[7])
			call.store<uint32_t>(call[7], uint32_t(std::max<size_t>(capacity, end + entry.size())));
		if (end + entry.size() > capacity) {
			call.fail(error_insufficient_buffer);
			return;
		}
		call.write(call[0] + end, entry);
		call.store<uint16_t>(call[0] + 4, uint16_t(count + 1));
		call.ret(1);
	});
	// GetEffectiveRightsFromAcl(list, trustee, rights): what the entries for the trustee and its groups allow, less what an earlier one denies.
	registry.add("GetEffectiveRightsFromAclW", 3, [&registry](ApiCall &call) {
		constexpr uint32_t by_sid = 0, by_name = 1;
		const size_t width = call.pointer_width();
		const uint32_t form = call.load<uint32_t>(call[1] + width + 4);
		auto trustee = call.load_pointer(call[1] + (width == 8 ? 24 : 16));
		if (form == by_name) {
			const auto sid = call.lend(std::vector<uint8_t>(68)), sid_size = call.lend({68, 0, 0, 0}), domain = call.lend(std::vector<uint8_t>(512)),
				domain_size = call.lend({0, 1, 0, 0}), kind = call.lend(std::vector<uint8_t>(4));
			if (!serve(registry, call, "LookupAccountNameW", {0, trustee, sid, sid_size, domain, domain_size, kind})) {
				call.ret(error_none_mapped);
				return;
			}
			trustee = sid;
		} else if (form != by_sid) {
			call.ret(error_invalid_parameter);
			return;
		}
		const auto asked = sid_at(call, trustee);
		std::vector<std::vector<uint8_t>> names{asked, make_sid(1, {0})};
		if (asked == user_sid())
			for (const auto &group : {make_sid(5, {11}), make_sid(5, {32, 545}), make_sid(5, {21, 1000, 1000, 1000, 513})})
				names.push_back(group);
		uint32_t allowed = call[0] ? 0 : 0x1f01ff, denied = 0;
		const uint16_t count = call[0] ? call.load<uint16_t>(call[0] + 4) : 0;
		uint64_t at = call[0] + 8;
		for (uint16_t index = 0; index < count; ++index) {
			constexpr uint8_t inherit_only = 8;
			const auto head = call.read(at, 8);
			uint16_t size = 0;
			uint32_t mask = 0;
			std::memcpy(&size, head.data() + 2, 2);
			std::memcpy(&mask, head.data() + 4, 4);
			if (head[0] <= 1 && !(head[1] & inherit_only) && std::find(names.begin(), names.end(), sid_at(call, at + 8)) != names.end())
				(head[0] ? denied : allowed) |= mask & ~(head[0] ? allowed : denied);
			at += size;
		}
		call.store<uint32_t>(call[2], allowed);
		call.ret(0);
	});
}

}
