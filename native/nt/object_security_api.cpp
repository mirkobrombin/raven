#include "access_token.h"
#include "file_objects.h"
#include "file_security.h"
#include "kernel_context.h"
#include "paths.h"
#include "text.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <functional>

// The security functions that carry whole descriptors: of files, of kernel objects and of the objects a program keeps for itself.

namespace raven {

namespace {

constexpr uint32_t error_file_not_found = 2, error_path_not_found = 3, error_access_denied = 5, error_invalid_handle = 6, error_not_enough_memory = 8, error_invalid_parameter = 87, error_insufficient_buffer = 122,
	error_invalid_name = 123,
	error_none_mapped = 1332, error_invalid_acl = 1336, error_invalid_descriptor = 1338, error_non_domain_sid = 1257;
constexpr uint16_t dacl_present = 0x4, sacl_present = 0x10, self_relative = 0x8000;
constexpr uint32_t status_invalid_handle = 0xc0000008U, status_invalid_parameter = 0xc000000dU, status_access_denied = 0xc0000022U, status_buffer_too_small = 0xc0000023U;
constexpr uint32_t file_object = 1; // SE_FILE_OBJECT
constexpr uint64_t current_process = UINT64_MAX, current_thread = UINT64_MAX - 1;

// Serves a call through another function of the registry.
uint64_t serve(const ApiRegistry &registry, ApiCall &call, std::string_view name, std::vector<uint64_t> arguments)
{
	auto inner = call.with(std::move(arguments));
	registry.handler(name)(inner);
	return inner.result;
}

// What an object of the runtime answers: the account owns it, and its list is null.
SecurityDescriptor open_object()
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
	auto &paths = context.paths;
	// The security of what a handle stands for: a file's own, and the open one of the runtime's objects.
	const auto security_of = [&objects, &paths](uint64_t handle) {
		const auto file = objects.object_as<FileObject>(handle);
		return file && !file->dos_path.empty() ? file_security(paths, file->dos_path, file->directory) : open_object();
	};
	const auto change_security = [&objects, &paths](uint64_t handle, uint32_t information, const SecurityDescriptor &given, bool inherits) -> uint32_t {
		const auto file = objects.object_as<FileObject>(handle);
		return file && !file->dos_path.empty() ? change_file_security(paths, file->dos_path, information, given, inherits) : 0;
	};
	// A file by its name: Windows answers with the error of the file that is not there.
	const auto security_by_name = [&paths](std::u16string_view name, uint32_t &status) -> std::optional<SecurityDescriptor> {
		const auto resolved = paths.resolve(name);
		status = !resolved ? error_invalid_name : resolved->exists ? 0 : resolved->parent_exists ? error_file_not_found : error_path_not_found;
		if (status)
			return std::nullopt;
		std::error_code error;
		return file_security(paths, name, std::filesystem::is_directory(resolved->host, error));
	};
	const auto file_name = [](ApiCall &call, bool wide) { return wide ? call.wide(call[0], 32768) : from_ansi(call.narrow(call[0], 32768), system_ansi_page()); };
	for (const bool wide : {true, false}) {
		registry.add(wide ? "GetFileSecurityW" : "GetFileSecurityA", 5, [security_by_name, file_name, wide](ApiCall &call) {
			uint32_t status;
			const auto found = security_by_name(file_name(call, wide), status);
			if (!found) {
				call.fail(status);
				return;
			}
			answer_descriptor(call, found->image(call.u32(1)), call[2], call.u32(3), call[4]);
		});
	}
	registry.add("SetFileSecurityW", 3, [&paths, file_name](ApiCall &call) {
		const auto given = security_descriptor_at(call, call[2]);
		const auto status = given ? change_file_security(paths, file_name(call, true), call.u32(1), *given, false) : error_invalid_descriptor;
		if (status) {
			call.fail(status);
			return;
		}
		call.ret(1);
	});
	registry.add("GetKernelObjectSecurity", 5, [known, security_of](ApiCall &call) {
		if (!known(call[0])) {
			call.fail(error_invalid_handle);
			return;
		}
		answer_descriptor(call, security_of(call[0]).image(call.u32(1)), call[2], call.u32(3), call[4]);
	});
	// The runtime's own objects keep no descriptor, so a new one is accepted for any that exists.
	registry.add("SetKernelObjectSecurity", 3, [known, change_security](ApiCall &call) {
		const auto given = known(call[0]) ? security_descriptor_at(call, call[2]) : std::nullopt;
		const auto status = !known(call[0]) ? error_invalid_handle : !given ? error_invalid_descriptor : change_security(call[0], call.u32(1), *given, false);
		if (status) {
			call.fail(status);
			return;
		}
		call.ret(1);
	});
	registry.add("NtQuerySecurityObject", 5, [known, security_of](ApiCall &call) {
		if (!known(call[0])) {
			call.ret(status_invalid_handle);
			return;
		}
		const auto bytes = security_of(call[0]).image(call.u32(1));
		if (call[4])
			call.store<uint32_t>(call[4], uint32_t(bytes.size()));
		if (!call[2] || call.u32(3) < bytes.size()) {
			call.ret(status_buffer_too_small);
			return;
		}
		call.write(call[2], bytes);
		call.ret(0);
	});
	registry.add("NtSetSecurityObject", 3, [known, change_security](ApiCall &call) {
		if (!known(call[0])) {
			call.ret(status_invalid_handle);
			return;
		}
		const auto given = security_descriptor_at(call, call[2]);
		call.ret(!given ? status_invalid_parameter : change_security(call[0], call.u32(1), *given, false) ? status_access_denied : 0);
	});
	// A descriptor as one block that the program frees with LocalFree; the owner, the group and the lists are pointers into it.
	const auto answer_parts = [&allocator](ApiCall &call, const SecurityDescriptor &found) {
		const auto bytes = found.image(call.u32(2));
		const auto block = call[7] ? allocator.allocate(bytes.size(), true) : 0;
		if (call[7] && !block) {
			call.ret(error_not_enough_memory);
			return;
		}
		if (block) {
			call.write(block, bytes);
			call.store_pointer(call[7], block);
		}
		constexpr std::array<std::pair<uint32_t, size_t>, 4> parts{{{want_owner, 4}, {want_group, 8}, {want_dacl, 16}, {want_sacl | want_label, 12}}};
		for (size_t index = 0; index < parts.size(); ++index) {
			uint32_t offset;
			std::memcpy(&offset, bytes.data() + parts[index].second, 4);
			if (call[3 + index] && (call.u32(2) & parts[index].first))
				call.store_pointer(call[3 + index], block && offset ? block + offset : 0);
		}
		call.ret(0);
	};
	// Objects other than files are owned by the account, and readable and usable by everyone.
	const auto shared_object = [] {
		std::vector<uint8_t> list{2, 0, 28, 0, 1, 0, 0, 0, 0, 0, 20, 0, 0xff, 0x01, 0x1f, 0};
		const auto everyone = make_sid(1, {0});
		list.insert(list.end(), everyone.begin(), everyone.end());
		auto found = open_object();
		found.dacl = std::move(list);
		return found;
	};
	registry.add("GetSecurityInfo", 8, [&objects, answer_parts, security_of, shared_object](ApiCall &call) {
		answer_parts(call, call.u32(1) == file_object && objects.object_as<FileObject>(call[0]) ? security_of(call[0]) : shared_object());
	});
	registry.add("GetNamedSecurityInfoW", 8, [answer_parts, security_by_name, shared_object](ApiCall &call) {
		uint32_t status = 0;
		const auto found = call.u32(1) == file_object ? security_by_name(call.wide(call[0], 32768), status) : shared_object();
		if (!found) {
			call.ret(status);
			return;
		}
		answer_parts(call, *found);
	});
	// The parts to set come apart: the owner, the group and the two lists.
	const auto given_parts = [](ApiCall &call) {
		SecurityDescriptor given;
		given.owner = sid_at(call, call[3]);
		given.group = sid_at(call, call[4]);
		given.dacl = acl_at(call, call[5]);
		given.sacl = acl_at(call, call[6]);
		return given;
	};
	registry.add("SetSecurityInfo", 7, [given_parts, change_security](ApiCall &call) {
		call.ret(call.u32(1) == file_object ? change_security(call[0], call.u32(2), given_parts(call), true) : 0);
	});
	registry.add("SetNamedSecurityInfoW", 7, [&paths, given_parts](ApiCall &call) {
		call.ret(call.u32(1) == file_object ? change_file_security(paths, call.wide(call[0], 32768), call.u32(2), given_parts(call), true) : 0);
	});
	// TreeResetNamedSecurityInfoW(name, type, parts, owner, group, list, system list, keep explicit entries, progress, when, context), and
	// TreeSetNamedSecurityInfoW, which has an action in place of the choice: 2 resets, and the others keep explicit entries.
	for (const bool by_action : {false, true})
		registry.add(by_action ? "TreeSetNamedSecurityInfoW" : "TreeResetNamedSecurityInfoW", 11, [&context, &allocator, &paths, given_parts, by_action](ApiCall &call) {
			if (!call[0]) {
				call.ret(error_invalid_parameter);
				return;
			}
			if (call.u32(1) != file_object) {
				call.ret(0);
				return;
			}
			constexpr uint32_t each_object = 2, on_error = 3, cancel = 4, before_and_on_error = 6;
			const bool keep = by_action ? call.u32(7) != 2 : call.u32(7) != 0;
			const uint32_t parts = call.u32(2);
			const auto progress = call[8], user = call[10];
			const auto given = given_parts(call);
			// Where the program changes its mind about being told, or ends the walk.
			const auto choice = allocator.allocate(8);
			uint32_t when = progress ? call.u32(9) : 0;
			const auto tell = [&](const std::u16string &name, uint32_t status, bool done) {
				if (when != each_object && when != before_and_on_error && !(when == on_error && status))
					return;
				const auto place = allocator.allocate((name.size() + 1) * 2);
				call.put_wide(place, name, name.size() + 1);
				call.store<uint32_t>(choice, when);
				const std::array<uint64_t, 5> arguments{place, status, choice, user, done};
				context.call(progress, arguments);
				when = call.load<uint32_t>(choice);
				allocator.release(place);
			};
			// What lies in the tree follows its folder again, and loses its own entries unless they are kept.
			const auto follow = [&](const std::u16string &name, bool folder) {
				auto below = file_security(paths, name, folder);
				uint32_t wanted = parts & (want_owner | want_group);
				below.owner = given.owner;
				below.group = given.group;
				for (const auto [part, list] : {std::pair(want_dacl, &below.dacl), std::pair(want_sacl, &below.sacl)})
					if (parts & part && (part == want_dacl || !keep)) {
						wanted |= part;
						if (!keep || list->empty())
							*list = {2, 0, 8, 0, 0, 0, 0, 0};
					}
				return change_file_security(paths, name, wanted | make_unprotected, below, true);
			};
			// A folder is told of before what is in it and again after; the first one only after.
			const std::function<uint32_t(const std::u16string &, bool)> walk = [&](const std::u16string &name, bool first) -> uint32_t {
				const auto seen = paths.resolve(name);
				std::error_code failed;
				const bool folder = seen && seen->exists && !std::filesystem::is_symlink(seen->host, failed) && std::filesystem::is_directory(seen->host, failed);
				const auto status = first ? change_file_security(paths, name, parts, given, true) : follow(name, folder);
				if (!status && folder) {
					if (!first)
						tell(name, 0, false);
					std::vector<std::u16string> children;
					for (const auto &entry : std::filesystem::directory_iterator(seen->host, failed))
						children.push_back(name + (name.ends_with(u'\\') ? u"" : u"\\") + from_utf8(entry.path().filename().string()));
					std::sort(children.begin(), children.end());
					for (const auto &child : children) {
						if (when == cancel)
							break;
						walk(child, false);
					}
				}
				if (when != cancel)
					tell(name, status, !status);
				return status;
			};
			const auto status = walk(call.wide(call[0], 32768), true);
			allocator.release(choice);
			call.ret(when == cancel ? error_access_denied : status);
		});
	// MakeAbsoluteSD(relative, absolute, size, dacl, size, sacl, size, owner, size, group, size): each part goes to a buffer of its own.
	registry.add("MakeAbsoluteSD", 11, [](ApiCall &call) {
		const auto found = security_descriptor_at(call, call[0]);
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
		if (const auto asked = call[1] ? security_descriptor_at(call, call[1]) : std::nullopt) {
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
		if (const auto found = security_descriptor_at(call, call[0]))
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
	// The SIDs a TRUSTEE stands for, its own first and then those of its groups; none, with the call answered, when it names no account.
	const auto trustee_sids = [&registry](ApiCall &call) -> std::vector<std::vector<uint8_t>> {
		constexpr uint32_t by_sid = 0, by_name = 1;
		const size_t width = call.pointer_width();
		const uint32_t form = call.load<uint32_t>(call[1] + width + 4);
		auto trustee = call.load_pointer(call[1] + (width == 8 ? 24 : 16));
		if (form == by_name) {
			const auto sid = call.lend(std::vector<uint8_t>(68)), sid_size = call.lend({68, 0, 0, 0}), domain = call.lend(std::vector<uint8_t>(512)),
				domain_size = call.lend({0, 1, 0, 0}), kind = call.lend(std::vector<uint8_t>(4));
			if (!serve(registry, call, "LookupAccountNameW", {0, trustee, sid, sid_size, domain, domain_size, kind})) {
				call.ret(error_none_mapped);
				return {};
			}
			trustee = sid;
		} else if (form != by_sid) {
			call.ret(error_invalid_parameter);
			return {};
		}
		const auto asked = sid_at(call, trustee);
		std::vector<std::vector<uint8_t>> names{asked, make_sid(1, {0})};
		if (asked == user_sid())
			for (const auto &group : {make_sid(5, {11}), make_sid(5, {32, 545}), make_sid(5, {21, 1000, 1000, 1000, 513})})
				names.push_back(group);
		return names;
	};
	// GetEffectiveRightsFromAcl(list, trustee, rights): what the entries for the trustee and its groups allow, less what an earlier one denies.
	registry.add("GetEffectiveRightsFromAclW", 3, [trustee_sids](ApiCall &call) {
		const auto names = trustee_sids(call);
		if (names.empty())
			return;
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
	// GetAuditedPermissionsFromAcl(list, trustee, audited when granted, audited when refused), from the audit entries of a system list.
	registry.add("GetAuditedPermissionsFromAclW", 4, [trustee_sids](ApiCall &call) {
		constexpr uint8_t audit_entry = 2, inherit_only = 8, successful = 0x40, failed = 0x80;
		if (!call[0] || !call[2] || !call[3]) {
			call.ret(error_invalid_parameter);
			return;
		}
		const auto names = trustee_sids(call);
		if (names.empty())
			return;
		uint32_t granted = 0, refused = 0;
		uint64_t at = call[0] + 8;
		for (uint16_t left = call.load<uint16_t>(call[0] + 4); left; --left) {
			const auto head = call.read(at, 8);
			uint16_t size = 0;
			uint32_t mask = 0;
			std::memcpy(&size, head.data() + 2, 2);
			std::memcpy(&mask, head.data() + 4, 4);
			if (head[0] == audit_entry && !(head[1] & inherit_only) && std::find(names.begin(), names.end(), sid_at(call, at + 8)) != names.end()) {
				granted |= head[1] & successful ? mask : 0;
				refused |= head[1] & failed ? mask : 0;
			}
			at += size;
		}
		call.store<uint32_t>(call[2], granted);
		call.store<uint32_t>(call[3], refused);
		call.ret(0);
	});
	// AdjustTokenGroups(token, reset, new state, size, previous state, needed): every group of the user's token is mandatory, so none can be
	// turned off, and turning on what is on changes nothing. The previous state holds the groups changed, none.
	registry.add("AdjustTokenGroups", 6, [&registry, &objects](ApiCall &call) {
		constexpr uint32_t adjust_groups = 0x40, token_groups = 2, enabled = 4, not_all_assigned = 1300, cannot_disable_mandatory = 1310;
		if (!objects.object_as<AccessToken>(call[0])) {
			call.fail(error_invalid_handle);
			return;
		}
		if (!(objects.access_of(call[0]) & adjust_groups)) {
			call.fail(error_access_denied);
			return;
		}
		const size_t width = call.pointer_width(), entry_size = 2 * width;
		uint32_t outcome = 0;
		if (!call.u32(1) && call[2]) {
			const auto needed = call.lend(std::vector<uint8_t>(4));
			serve(registry, call, "GetTokenInformation", {call[0], token_groups, 0, 0, needed});
			const uint32_t size = call.load<uint32_t>(needed);
			const auto held = call.lend(std::vector<uint8_t>(size));
			std::vector<std::vector<uint8_t>> groups;
			if (serve(registry, call, "GetTokenInformation", {call[0], token_groups, held, size, needed}))
				for (uint32_t index = 0; index < call.load<uint32_t>(held); ++index)
					groups.push_back(sid_at(call, call.load_pointer(held + width + index * entry_size)));
			const uint32_t count = call.load<uint32_t>(call[2]);
			for (uint32_t index = 0; index < count; ++index) {
				const uint64_t entry = call[2] + width + index * entry_size;
				if (std::find(groups.begin(), groups.end(), sid_at(call, call.load_pointer(entry))) == groups.end())
					outcome = not_all_assigned;
				else if (!(call.load<uint32_t>(entry + width) & enabled)) {
					call.fail(cannot_disable_mandatory);
					return;
				}
			}
		}
		if (call[4]) {
			const uint32_t needed = uint32_t(width);
			if (call[5])
				call.store<uint32_t>(call[5], needed);
			if (call.u32(3) < needed) {
				call.fail(error_insufficient_buffer);
				return;
			}
			call.store<uint32_t>(call[4], 0);
		}
		call.set_last_error(outcome);
		call.ret(1);
	});
	// Window stations and desktops: a descriptor as those of the objects without one of their own. The information asked for is behind a pointer.
	registry.add("GetUserObjectSecurity", 5, [&registry](ApiCall &call) {
		if (!call[1]) {
			call.fail(error_invalid_parameter);
			return;
		}
		call.ret(serve(registry, call, "GetKernelObjectSecurity", {call[0], call.load<uint32_t>(call[1]), call[2], call.u32(3), call[4]}));
	});
	registry.add("SetUserObjectSecurity", 3, [&registry](ApiCall &call) {
		if (!call[1]) {
			call.fail(error_invalid_parameter);
			return;
		}
		call.ret(serve(registry, call, "SetKernelObjectSecurity", {call[0], call.load<uint32_t>(call[1]), call[2]}));
	});
}

}
