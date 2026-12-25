#include "file_security.h"

#include "access_token.h"
#include "paths.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <sys/stat.h>
#include <sys/xattr.h>

namespace raven {

namespace {

constexpr uint16_t dacl_present = 0x4, dacl_defaulted = 0x8, sacl_present = 0x10, dacl_asks_inheritance = 0x100, dacl_inherited = 0x400,
	dacl_protected = 0x1000, self_relative = 0x8000;
constexpr uint16_t dacl_bits = 0x150c, sacl_bits = 0x2a30;
constexpr uint8_t to_files = 0x1, to_folders = 0x2, stops_there = 0x4, only_below = 0x8, came_from_folder = 0x10;
constexpr uint32_t full_access = 0x1f01ffU, read_run = 0x1200a9U, modify = 0x1301bfU, generic_all = 0x10000000U;
constexpr uint32_t make_protected = 0x80000000U, make_unprotected = 0x20000000U;
constexpr uint32_t error_file_not_found = 2, error_path_not_found = 3, error_access_denied = 5, error_invalid_name = 123, error_invalid_owner = 1307;
constexpr size_t acl_header = 8, ace_sid = 8;
constexpr const char *attribute = "user.raven.security";

// An access list under construction.
class AccessList {
public:
	void add(std::span<const uint8_t> entry, uint8_t flags)
	{
		const size_t at = bytes.size();
		bytes.insert(bytes.end(), entry.begin(), entry.end());
		bytes[at + 1] = flags;
		++count;
		revision = std::max<uint8_t>(revision, entry[0] >= 5 && entry[0] <= 8 ? 4 : 2);
	}
	void add(uint8_t flags, uint32_t mask, const std::vector<uint8_t> &sid)
	{
		std::vector<uint8_t> entry(ace_sid);
		const auto size = uint16_t(ace_sid + sid.size());
		std::memcpy(entry.data() + 2, &size, 2);
		std::memcpy(entry.data() + 4, &mask, 4);
		entry.insert(entry.end(), sid.begin(), sid.end());
		add(entry, flags);
	}
	std::vector<uint8_t> take()
	{
		const auto size = uint16_t(bytes.size());
		bytes[0] = revision;
		std::memcpy(bytes.data() + 2, &size, 2);
		std::memcpy(bytes.data() + 4, &count, 2);
		return std::move(bytes);
	}

private:
	std::vector<uint8_t> bytes = std::vector<uint8_t>(acl_header);
	uint16_t count = 0;
	uint8_t revision = 2;
};

template<typename Work>
void each_entry(const std::vector<uint8_t> &acl, Work work)
{
	if (acl.size() < acl_header)
		return;
	uint16_t count, size;
	std::memcpy(&count, acl.data() + 4, 2);
	for (size_t at = acl_header; count-- && at + 4 <= acl.size(); at += size) {
		std::memcpy(&size, acl.data() + at + 2, 2);
		if (size < 4 || at + size > acl.size())
			return;
		work(std::span(acl).subspan(at, size));
	}
}

std::vector<uint8_t> users_group() { return make_sid(5, {21, 1000, 1000, 1000, 513}); }

// The entry as it applies to what is made in the folder: CREATOR OWNER and CREATOR GROUP stand for its owner and group, and the generic
// rights are those of a file.
std::vector<uint8_t> applied(std::span<const uint8_t> entry, const SecurityDescriptor &made)
{
	std::vector<uint8_t> result(entry.begin(), entry.end());
	if (entry[0] > 1 || entry.size() < ace_sid + 8)
		return result;
	const std::vector<uint8_t> sid(entry.begin() + ace_sid, entry.end());
	const auto &stands_for = sid == make_sid(3, {0}) ? made.owner : sid == make_sid(3, {1}) ? made.group : sid;
	uint32_t mask;
	std::memcpy(&mask, entry.data() + 4, 4);
	constexpr std::pair<uint32_t, uint32_t> file_rights[] = {{0x80000000U, 0x120089U}, {0x40000000U, 0x120116U}, {0x20000000U, 0x1200a0U}, {generic_all, full_access}};
	for (const auto &[generic, rights] : file_rights)
		if (mask & generic)
			mask = (mask & ~generic) | rights;
	result.resize(ace_sid);
	result.insert(result.end(), stands_for.begin(), stands_for.end());
	const auto size = uint16_t(result.size());
	std::memcpy(result.data() + 2, &size, 2);
	std::memcpy(result.data() + 4, &mask, 4);
	return result;
}

// What the entries of a folder become on something in it.
void inherit(const std::vector<uint8_t> &folder, const SecurityDescriptor &made, bool directory, AccessList &list)
{
	each_entry(folder, [&](std::span<const uint8_t> entry) {
		const uint8_t flags = entry[1];
		if (!(flags & (directory ? to_files | to_folders : to_files)))
			return;
		const bool applies = !directory || (flags & to_folders), passes = directory && !(flags & stops_there);
		const uint8_t below = passes ? flags & (to_files | to_folders) : 0;
		const auto own = applied(entry, made);
		if (applies && std::equal(own.begin(), own.end(), entry.begin(), entry.end())) {
			list.add(entry, came_from_folder | below);
			return;
		}
		if (applies)
			list.add(own, came_from_folder);
		if (passes)
			list.add(entry, came_from_folder | below | only_below);
	});
}

// A file or directory carries the list Windows gives it. The drive's root, Windows and the Program Files folders belong to
// TrustedInstaller; what an installer creates in them inherits their list and belongs to the administrators. Only those, SYSTEM and
// TrustedInstaller may change them, the users may read and run them, and programs such as installers check that before they trust a
// folder. Everywhere else the account owns what it has, with SYSTEM and the administrators.
SecurityDescriptor usual_security(std::u16string path, bool directory)
{
	for (auto &character : path)
		character = character >= u'a' && character <= u'z' ? char16_t(character - 32) : character;
	const auto system = make_sid(5, {18}), administrators = make_sid(5, {32, 544}), users = make_sid(5, {32, 545});
	const auto installer = make_sid(5, {80, 956008885, 3418522649U, 1831038044, 1853292631, 2271478464U});
	// Entries of a directory pass to what is made in it; an entry only for those does not apply to the folder.
	const uint8_t passed = directory ? to_files | to_folders : 0, below = to_files | to_folders | only_below;
	AccessList list;
	if (path.size() == 2 && path[1] == u':') {
		list.add(passed, full_access, administrators);
		list.add(passed, full_access, system);
		list.add(passed, read_run, users);
		list.add(0, 0x4, make_sid(5, {11}));
		list.add(below, modify, make_sid(5, {11}));
		return {dacl_present | dacl_protected, installer, system, {}, list.take()};
	}
	std::u16string_view top;
	for (const std::u16string_view folder : {u"C:\\WINDOWS", u"C:\\PROGRAM FILES", u"C:\\PROGRAM FILES (X86)"})
		if (path.starts_with(folder) && (path.size() == folder.size() || path[folder.size()] == u'\\'))
			top = folder;
	if (!top.empty()) {
		const bool own = path.size() == top.size();
		const uint8_t flags = uint8_t(passed | (own ? 0 : came_from_folder));
		list.add(flags, full_access, installer);
		list.add(flags, full_access, system);
		list.add(flags, full_access, administrators);
		list.add(flags, read_run, users);
		list.add(flags, read_run, make_sid(15, {2, 1}));
		if (directory)
			list.add(uint8_t(below | (own ? 0 : came_from_folder)), generic_all, make_sid(3, {0}));
		return {uint16_t(dacl_present | dacl_inherited | (own ? dacl_protected : 0)), own ? installer : administrators, system, {}, list.take()};
	}
	for (const auto &sid : {system, administrators, user_sid()})
		list.add(uint8_t(passed | came_from_folder), full_access, sid);
	return {dacl_present | dacl_inherited, user_sid(), users_group(), {}, list.take()};
}

// The parts a program set, from the block kept with the file.
std::optional<SecurityDescriptor> kept_with(const std::filesystem::path &host)
{
	std::vector<uint8_t> block(0x10000);
	const auto size = ::getxattr(host.c_str(), attribute, block.data(), block.size());
	if (size < 20)
		return std::nullopt;
	block.resize(size_t(size));
	const auto part = [&](size_t field, bool list) -> std::vector<uint8_t> {
		uint32_t at;
		std::memcpy(&at, block.data() + field, 4);
		if (!at || at + acl_header > block.size())
			return {};
		uint16_t length;
		std::memcpy(&length, block.data() + at + 2, 2);
		const size_t bytes = list ? length : acl_header + 4 * size_t(block[at + 1]);
		return at + bytes <= block.size() ? std::vector<uint8_t>(block.begin() + at, block.begin() + at + ptrdiff_t(bytes)) : std::vector<uint8_t>();
	};
	SecurityDescriptor kept;
	std::memcpy(&kept.control, block.data() + 2, 2);
	kept.owner = part(4, false);
	kept.group = part(8, false);
	kept.sacl = part(12, true);
	kept.dacl = part(16, true);
	return kept;
}

uint32_t keep_with(const std::filesystem::path &host, const SecurityDescriptor &descriptor)
{
	const auto block = descriptor.image();
	const auto set = [&] { return ::setxattr(host.c_str(), attribute, block.data(), block.size(), 0) ? errno : 0; };
	int error = set();
	struct stat metadata{};
	// The read-only flag does not stop the owner of a file from changing its security, but the host's permissions do.
	if (error == EACCES && !::stat(host.c_str(), &metadata) && !::chmod(host.c_str(), (metadata.st_mode & 07777) | 0200)) {
		error = set();
		::chmod(host.c_str(), metadata.st_mode & 07777);
	}
	// A volume without room for attributes behaves as one without security, where setting it changes nothing.
	return error == EACCES || error == EPERM || error == EROFS ? error_access_denied : 0;
}

// The folder that holds a path, and none for the root of a drive.
std::u16string folder_of(const std::u16string &path)
{
	const auto slash = path.find_last_of(u'\\');
	return slash == path.npos ? std::u16string() : path.substr(0, slash);
}

std::optional<SecurityDescriptor> kept_at(const NativePaths &paths, const std::u16string &path)
{
	const auto found = paths.resolve(path.size() == 2 ? path + u"\\" : path);
	return found && found->exists ? kept_with(found->host) : std::nullopt;
}

bool list_set_above(const NativePaths &paths, const std::u16string &path)
{
	for (auto folder = folder_of(path); folder.size() >= 2; folder = folder_of(folder))
		if (const auto kept = kept_at(paths, folder); kept && kept->control & dacl_present)
			return true;
	return false;
}

SecurityDescriptor security_of(const NativePaths &paths, const std::u16string &path, bool directory)
{
	auto result = usual_security(path, directory);
	const auto kept = kept_at(paths, path);
	if (kept) {
		if (!kept->owner.empty())
			result.owner = kept->owner;
		if (!kept->group.empty())
			result.group = kept->group;
		result.sacl = kept->sacl;
		result.control |= kept->control & sacl_bits;
	}
	const bool own = kept && kept->control & dacl_present;
	if (own && !(kept->control & dacl_inherited)) {
		result.control = uint16_t((result.control & ~dacl_bits) | (kept->control & dacl_bits));
		result.dacl = kept->dacl;
		return result;
	}
	const bool above = !(result.control & dacl_protected) && list_set_above(paths, path);
	if (!own && !above)
		return result;
	AccessList list;
	if (own)
		each_entry(kept->dacl, [&](std::span<const uint8_t> entry) { list.add(entry, entry[1]); });
	if (above)
		inherit(security_of(paths, folder_of(path), true).dacl, result, directory, list);
	else
		each_entry(result.dacl, [&](std::span<const uint8_t> entry) {
			if (entry[1] & came_from_folder)
				list.add(entry, entry[1]);
		});
	result.control = uint16_t((result.control & ~dacl_bits) | dacl_present | dacl_inherited);
	result.dacl = list.take();
	return result;
}

// A full path without the prefix of the long ones and the "\" at its end.
std::u16string plain(const NativePaths &paths, std::u16string_view path)
{
	auto whole = paths.full(path);
	if (whole.starts_with(u"\\\\?\\"))
		whole.erase(0, 4);
	std::replace(whole.begin(), whole.end(), u'/', u'\\');
	while (whole.size() > 2 && whole.back() == u'\\')
		whole.pop_back();
	return whole;
}

}

std::vector<uint8_t> sid_at(ApiCall &call, uint64_t address)
{
	return address ? call.read(address, 8 + 4 * size_t(call.load<uint8_t>(address + 1))) : std::vector<uint8_t>();
}

std::vector<uint8_t> acl_at(ApiCall &call, uint64_t address)
{
	return address ? call.read(address, std::max<uint16_t>(call.load<uint16_t>(address + 2), acl_header)) : std::vector<uint8_t>();
}

std::vector<uint8_t> SecurityDescriptor::image(uint32_t wanted) const
{
	std::vector<uint8_t> bytes(20);
	bytes[0] = 1;
	uint16_t flags = uint16_t(control | self_relative);
	if (!(wanted & want_dacl))
		flags = uint16_t(flags & ~dacl_bits);
	if (!(wanted & (want_sacl | want_label)))
		flags = uint16_t(flags & ~sacl_bits);
	std::memcpy(bytes.data() + 2, &flags, 2);
	const auto place = [&](size_t at, const std::vector<uint8_t> &part, uint32_t which) {
		if (!(wanted & which) || part.empty())
			return;
		const auto offset = uint32_t(bytes.size());
		std::memcpy(bytes.data() + at, &offset, 4);
		bytes.insert(bytes.end(), part.begin(), part.end());
		bytes.resize((bytes.size() + 3) / 4 * 4);
	};
	place(12, sacl, want_sacl | want_label);
	place(16, dacl, want_dacl);
	place(4, owner, want_owner);
	place(8, group, want_group);
	return bytes;
}

std::optional<SecurityDescriptor> security_descriptor_at(ApiCall &call, uint64_t address)
{
	if (!address || call.load<uint8_t>(address) != 1)
		return std::nullopt;
	SecurityDescriptor found;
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

SecurityDescriptor file_security(const NativePaths &paths, std::u16string_view path, bool directory)
{
	return security_of(paths, plain(paths, path), directory);
}

uint32_t change_file_security(const NativePaths &paths, std::u16string_view path, uint32_t information, const SecurityDescriptor &given, bool inherits)
{
	const auto seen = paths.resolve(path);
	if (!seen)
		return error_invalid_name;
	if (!seen->exists)
		return seen->parent_exists ? error_file_not_found : error_path_not_found;
	if ((information & want_owner) && given.owner.empty())
		return error_invalid_owner;
	const auto target = paths.resolve_change(path);
	if (!target)
		return error_access_denied;
	auto kept = kept_with(target->host).value_or(SecurityDescriptor{});
	if (information & want_owner)
		kept.owner = given.owner;
	if (information & want_group)
		kept.group = given.group;
	if (information & (want_sacl | want_label)) {
		kept.sacl = given.sacl;
		kept.control = uint16_t((kept.control & ~sacl_bits) | sacl_present | (given.control & sacl_bits));
	}
	if (information & want_dacl) {
		const bool was_protected = kept.control & dacl_present && kept.control & dacl_protected;
		const bool stays = information & make_protected || (was_protected && !(information & make_unprotected));
		// A program that works the inheritance out itself says so with both bits.
		const uint16_t worked_out = dacl_asks_inheritance | dacl_inherited;
		const bool follows = !given.dacl.empty() && (inherits ? !stays : (given.control & worked_out) == worked_out && !(given.control & dacl_protected));
		kept.control = uint16_t((kept.control & ~dacl_bits) | dacl_present | (follows ? dacl_inherited : 0) |
			(inherits ? (stays ? dacl_protected : 0) : given.control & (dacl_protected | dacl_defaulted)));
		kept.dacl = given.dacl;
		if (!given.dacl.empty() && (follows || inherits)) {
			AccessList list;
			each_entry(given.dacl, [&](std::span<const uint8_t> entry) {
				if (!follows || !(entry[1] & came_from_folder))
					list.add(entry, uint8_t(entry[1] & ~came_from_folder));
			});
			kept.dacl = list.take();
		}
	}
	return keep_with(target->host, kept);
}

void copy_file_security(const std::filesystem::path &from, const std::filesystem::path &to)
{
	if (const auto kept = kept_with(from))
		keep_with(to, *kept);
}

void keep_created_security(ApiCall &call, const NativePaths &paths, std::u16string_view path, uint64_t attributes)
{
	const auto given = attributes ? security_descriptor_at(call, call.load_pointer(attributes + call.pointer_width())) : std::nullopt;
	if (!given)
		return;
	const uint32_t information = (given->owner.empty() ? 0 : want_owner) | (given->group.empty() ? 0 : want_group) |
		(given->control & dacl_present ? want_dacl : 0) | (given->control & sacl_present ? want_sacl : 0);
	if (information)
		change_file_security(paths, path, information | (given->control & dacl_protected ? make_protected : make_unprotected), *given, true);
}

}
