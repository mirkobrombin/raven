#include "access_token.h"
#include "actctx.h"
#include "record_block.h"
#include "text.h"

#include <algorithm>
#include <functional>

#include <unistd.h>

// netapi32.dll: the accounts and groups of the computer, its place in a workgroup, and the lists of shares, sessions and connections,
// which are empty: the computer serves nothing to others and belongs to no domain.

namespace raven {

namespace {

constexpr uint32_t error_access_denied = 5, error_out_of_memory = 8, error_not_supported = 50, error_bad_network_path = 53, error_invalid_parameter = 87,
	error_invalid_level = 124, error_more_data = 234, error_no_such_domain = 1355, error_no_such_alias = 1376, error_not_connected = 2250,
	group_not_found = 2220, user_not_found = 2221, share_not_found = 2310, not_shared = 2311, session_not_found = 2312, file_not_found = 2314,
	domain_not_found = 2453, no_browser_servers = 6118;
constexpr uint32_t users_group = 513, normal_account = 0x10201, administrator = 2, never = UINT32_MAX;

std::u16string computer_name()
{
	char host[256] = {};
	::gethostname(host, sizeof host - 1);
	auto name = from_utf8(host);
	name = name.substr(0, std::min<size_t>(name.find(u'.'), 15));
	for (auto &character : name)
		character = upper_case(character);
	return name;
}

struct Group {
	const char16_t *name, *comment;
	uint32_t relative;
	bool holds_user;
};
constexpr Group local_groups[] = {{u"Administrators", u"Administrators have complete and unrestricted access to the computer", 544, true},
	{u"Users", u"Users are prevented from making accidental or intentional system-wide changes", 545, true},
	{u"Guests", u"Guests have the same access as members of the Users group by default", 546, false}};

const Group *find_group(std::u16string_view name)
{
	for (const auto &group : local_groups)
		if (equal_fold(name, group.name))
			return &group;
	return nullptr;
}

std::vector<uint8_t> all_hours()
{
	return std::vector<uint8_t>(21, 0xff);
}

// USER_INFO_0 to 4, 10, 11, 20 and 23 of the one account there is.
bool add_user(RecordBlock &block, uint32_t level, const std::u16string &name)
{
	const auto relative = user_sid();
	uint32_t id = 0;
	std::memcpy(&id, relative.data() + relative.size() - 4, 4);
	block.text(name);
	if (level >= 1 && level <= 4) {
		block.nothing().numbers({0, administrator}).text(u"").text(u"").number(normal_account).text(u"");
		if (level >= 2)
			block.number(0).text(name).text(u"").text(u"").text(u"").numbers({0, 0, never, never, 168}).bytes(all_hours()).numbers({0, 0}).text(u"\\\\*").numbers({0, 0});
		if (level == 3)
			block.number(id);
		else if (level == 4)
			block.bytes(user_sid());
		if (level >= 3)
			block.number(users_group).text(u"").text(u"").number(0);
	} else if (level == 10 || level == 11) {
		block.text(u"").text(u"").text(name);
		if (level == 11)
			block.numbers({administrator, 0, 0}).text(u"").text(u"").numbers({0, 0, 0, 0}).text(u"\\\\*").number(0).text(u"").numbers({never, 168}).bytes(all_hours()).number(0);
	} else if (level == 20 || level == 23) {
		block.text(name).text(u"").number(normal_account);
		if (level == 20)
			block.number(id);
		else
			block.bytes(user_sid());
	} else if (level) {
		return false;
	}
	block.end();
	return true;
}

// GROUP_INFO_0 to 3 of the group every account of the computer is in.
bool add_global_group(RecordBlock &block, uint32_t level)
{
	constexpr uint32_t enabled = 7;
	block.text(u"None");
	if (level)
		block.text(u"Ordinary users");
	if (level == 2)
		block.number(users_group);
	else if (level == 3)
		block.bytes(make_sid(5, {21, 1000, 1000, 1000, users_group}));
	if (level >= 2)
		block.number(enabled);
	block.end();
	return level <= 3;
}

// Each handler keeps a copy of its own.
class NetworkAccounts {
public:
	NetworkAccounts(ApiRegistry &registry, KernelContext &context) : registry(registry), context(context) {}

	void add_all()
	{
		add_users();
		add_groups();
		add_computer();
		add_domains();
		add_empty_lists();
		add_refusals();
	}

private:
	using Fill = std::function<uint32_t(ApiCall &, RecordBlock &)>;

	// Whether a server is this computer, by any of its names.
	static bool here(ApiCall &call, uint64_t address)
	{
		if (!address)
			return true;
		auto name = call.wide(address, 256);
		while (name.starts_with(u'\\'))
			name.erase(0, 1);
		char host[256] = {};
		::gethostname(host, sizeof host - 1);
		const auto full = from_utf8(host);
		return name.empty() || name == u"." || equal_fold(name, u"localhost") || name == u"127.0.0.1" || equal_fold(name, full) || equal_fold(name, full.substr(0, full.find(u'.'))) ||
			equal_fold(name, computer_name());
	}

	// A list or a structure in a block NetApiBufferFree gives back, whose address goes to an argument; with a list the numbers of its
	// entries follow, after the length the program would like it to have.
	void give(const char *name, uint32_t arguments, size_t buffer, bool list, Fill fill)
	{
		registry.add(name, arguments, [*this, buffer, list, fill = std::move(fill)](ApiCall &call) {
			if (!call[buffer] || (list && (!call[buffer + 2] || !call[buffer + 3]))) {
				call.ret(error_invalid_parameter);
				return;
			}
			call.store_pointer(call[buffer], 0);
			RecordBlock block(call.pointer_width());
			uint32_t status = here(call, call[0]) ? fill(call, block) : error_bad_network_path;
			if (!status && (block.count() || !list)) {
				const auto address = block.place(call, context.allocator);
				call.store_pointer(call[buffer], address);
				status = address ? 0 : error_out_of_memory;
			}
			if (list)
				for (const size_t index : {buffer + 2, buffer + 3})
					call.store<uint32_t>(call[index], status ? 0 : uint32_t(block.count()));
			call.ret(status);
		});
	}

	bool is_user(ApiCall &call, uint64_t name) const { return name && equal_fold(call.wide(name, 256), context.paths.user_name()); }

	void add_users()
	{
		give("NetUserGetInfo", 4, 3, false, [*this](ApiCall &call, RecordBlock &block) {
			return !is_user(call, call[1]) ? user_not_found : add_user(block, call.u32(2), context.paths.user_name()) ? 0 : error_invalid_level;
		});
		give("NetUserEnum", 8, 3, true, [*this](ApiCall &call, RecordBlock &block) {
			constexpr uint32_t normal = 2;
			// A filter that leaves out ordinary accounts leaves none.
			if (call.u32(2) && !(call.u32(2) & normal))
				return 0U;
			return add_user(block, call.u32(1), context.paths.user_name()) ? 0 : error_invalid_level;
		});
		give("NetUserGetGroups", 7, 3, true, [*this](ApiCall &call, RecordBlock &block) {
			if (!is_user(call, call[1]) || call.u32(2) > 1)
				return call.u32(2) > 1 ? error_invalid_level : user_not_found;
			block.text(u"None");
			if (call.u32(2))
				block.number(7);
			block.end();
			return 0U;
		});
		give("NetUserGetLocalGroups", 8, 4, true, [*this](ApiCall &call, RecordBlock &block) {
			if (call.u32(2) || !call[1])
				return call.u32(2) ? error_invalid_level : error_invalid_parameter;
			// The account may come after the name of the computer.
			auto name = call.wide(call[1], 256);
			name.erase(0, name.rfind(u'\\') + 1);
			if (!equal_fold(name, context.paths.user_name()))
				return user_not_found;
			for (const auto &group : local_groups)
				if (group.holds_user)
					block.text(group.name).end();
			return 0U;
		});
		give("NetUserModalsGet", 3, 2, false, [](ApiCall &call, RecordBlock &block) {
			constexpr uint32_t days = 86400, minutes = 60, standalone = 3;
			switch (call.u32(1)) {
			case 0: block.numbers({0, 42 * days, 0, never, 0}); return 0U;
			case 1: block.number(standalone).text(u""); return 0U;
			case 2: block.text(computer_name()).bytes(make_sid(5, {21, 1000, 1000, 1000})); return 0U;
			case 3: block.numbers({30 * minutes, 30 * minutes, 0}); return 0U;
			default: return error_invalid_level;
			}
		});
	}

	void add_groups()
	{
		give("NetGroupEnum", 7, 2, true, [](ApiCall &call, RecordBlock &block) { return add_global_group(block, call.u32(1)) ? 0 : error_invalid_level; });
		give("NetGroupGetInfo", 4, 3, false, [](ApiCall &call, RecordBlock &block) {
			if (!call[1] || !equal_fold(call.wide(call[1], 256), u"None"))
				return group_not_found;
			return add_global_group(block, call.u32(2)) ? 0 : error_invalid_level;
		});
		give("NetGroupGetUsers", 8, 3, true, [*this](ApiCall &call, RecordBlock &block) {
			if (!call[1] || !equal_fold(call.wide(call[1], 256), u"None") || call.u32(2) > 1)
				return call.u32(2) > 1 ? error_invalid_level : group_not_found;
			block.text(context.paths.user_name());
			if (call.u32(2))
				block.number(7);
			block.end();
			return 0U;
		});
		const auto add_local = [](RecordBlock &block, uint32_t level, const Group &group) {
			block.text(group.name);
			if (level)
				block.text(group.comment);
			block.end();
		};
		give("NetLocalGroupEnum", 7, 2, true, [add_local](ApiCall &call, RecordBlock &block) {
			if (call.u32(1) > 1)
				return error_invalid_level;
			for (const auto &group : local_groups)
				add_local(block, call.u32(1), group);
			return 0U;
		});
		give("NetLocalGroupGetInfo", 4, 3, false, [add_local](ApiCall &call, RecordBlock &block) {
			const auto *group = call[1] ? find_group(call.wide(call[1], 256)) : nullptr;
			if (!group || call.u32(2) > 1)
				return group ? error_invalid_level : group_not_found;
			add_local(block, call.u32(2), *group);
			return 0U;
		});
		// LOCALGROUP_MEMBERS_INFO_0 to 3: the account by its SID, its name or both.
		give("NetLocalGroupGetMembers", 8, 3, true, [*this](ApiCall &call, RecordBlock &block) {
			constexpr uint32_t a_user = 1;
			const auto *group = call[1] ? find_group(call.wide(call[1], 256)) : nullptr;
			const uint32_t level = call.u32(2);
			if (!group || level > 3)
				return group ? error_invalid_level : error_no_such_alias;
			if (!group->holds_user)
				return 0U;
			const auto user = context.paths.user_name(), full = computer_name() + u'\\' + user;
			if (level != 3)
				block.bytes(user_sid());
			if (level == 1 || level == 2)
				block.number(a_user);
			if (level)
				block.text(level == 1 ? user : full);
			block.end();
			return 0U;
		});
	}

	void add_computer()
	{
		give("NetServerGetInfo", 3, 2, false, [*this](ApiCall &call, RecordBlock &block) {
			constexpr uint32_t nt = 500, workstation = 0x1003, no_disconnect = never;
			const uint32_t level = call.u32(1);
			if (level < 100 || level > 102)
				return error_invalid_level;
			const auto version = activation_contexts().system_version();
			block.number(nt).text(computer_name());
			if (level > 100)
				block.numbers({version.major, version.minor, workstation}).text(u"");
			if (level > 101)
				block.numbers({10, no_disconnect, 1, 240, 3000, 0}).text(u"C:\\");
			return 0U;
		});
		give("NetWkstaUserEnum", 7, 2, true, [*this](ApiCall &call, RecordBlock &block) {
			if (call.u32(1) > 1)
				return error_invalid_level;
			block.text(context.paths.user_name());
			if (call.u32(1))
				block.text(computer_name()).text(u"").text(computer_name());
			block.end();
			return 0U;
		});
		give("NetWkstaUserGetInfo", 3, 2, false, [*this](ApiCall &call, RecordBlock &block) {
			constexpr uint32_t other_domains = 1101;
			const uint32_t level = call.u32(1);
			if (level > 1 && level != other_domains)
				return error_invalid_level;
			block.text(level == other_domains ? u"" : context.paths.user_name());
			if (level == 1)
				block.text(computer_name()).text(u"").text(computer_name());
			return 0U;
		});
		// NetValidateName(server, name, account, password, type): no domain has a name here, any other is free.
		registry.add("NetValidateName", 5, [](ApiCall &call) {
			constexpr uint32_t domain = 3;
			call.ret(!call[1] ? error_invalid_parameter : call.u32(4) == domain ? error_no_such_domain : 0);
		});
		registry.add("NetApiBufferAllocate", 2, [*this](ApiCall &call) {
			const auto block = call[1] ? context.allocator.allocate(std::max(1U, call.u32(0)), true) : 0;
			if (call[1])
				call.store_pointer(call[1], block);
			call.ret(block ? 0 : call[1] ? error_out_of_memory : error_invalid_parameter);
		});
		registry.add("NetpGetComputerName", 1, [*this](ApiCall &call) {
			if (!call[0]) {
				call.ret(error_invalid_parameter);
				return;
			}
			const auto name = computer_name();
			const auto block = context.allocator.allocate((name.size() + 1) * 2, true);
			if (block)
				call.put_wide(block, name, name.size() + 1);
			call.store_pointer(call[0], block);
			call.ret(block ? 0 : error_out_of_memory);
		});
		// NetApiBufferReallocate(old, size, new): a size of zero frees the block.
		registry.add("NetApiBufferReallocate", 3, [*this](ApiCall &call) {
			if (!call[2]) {
				call.ret(error_invalid_parameter);
				return;
			}
			const uint64_t old = call[0], size = call.u32(1), had = old ? context.allocator.size(old) : 0;
			if (had == UINT64_MAX) {
				call.ret(error_invalid_parameter);
				return;
			}
			const uint64_t block = size ? context.allocator.allocate(size, true) : 0;
			if (size && !block) {
				call.ret(error_out_of_memory);
				return;
			}
			if (block && old)
				call.write(block, call.read(old, size_t(std::min(size, had))));
			if (old)
				context.allocator.release(old);
			call.store_pointer(call[2], block);
			call.ret(0);
		});
		registry.add("NetApiBufferSize", 2, [*this](ApiCall &call) {
			const uint64_t size = call[0] ? context.allocator.size(call[0]) : UINT64_MAX;
			if (size == UINT64_MAX || !call[1]) {
				call.ret(error_invalid_parameter);
				return;
			}
			call.store<uint32_t>(call[1], uint32_t(size));
			call.ret(0);
		});
	}

	void add_domains()
	{
		registry.add("NetGetDCName", 3, [](ApiCall &call) { call.ret(domain_not_found); });
		registry.add("NetGetAnyDCName", 3, [](ApiCall &call) { call.ret(error_no_such_domain); });
		for (const char *name : {"DsGetDcNameW", "DsGetDcNameA"})
			registry.add(name, 6, [](ApiCall &call) { call.ret(error_no_such_domain); });
		// DSROLE_PRIMARY_DOMAIN_INFO_BASIC, the state of an upgrade or of a change of role: a workstation of its own, and neither.
		registry.add("DsRoleGetPrimaryDomainInformation", 3, [*this](ApiCall &call) {
			constexpr uint32_t basic = 1, upgrade = 2, operation = 3;
			const uint32_t level = call.u32(1);
			if (!call[2] || level < basic || level > operation) {
				call.ret(error_invalid_parameter);
				return;
			}
			RecordBlock block(call.pointer_width());
			block.number(0);
			if (level == upgrade)
				block.number(0);
			else if (level == basic)
				block.number(0).text(u"WORKGROUP").nothing().nothing().numbers({0, 0, 0, 0});
			const auto address = block.place(call, context.allocator);
			call.store_pointer(call[2], address);
			call.ret(address ? 0 : error_out_of_memory);
		});
		registry.add("DsRoleFreeMemory", 1, [*this](ApiCall &call) {
			if (call[0])
				context.allocator.release(call[0]);
		});
		registry.add("NetGetAadJoinInformation", 2, [](ApiCall &call) {
			constexpr uint32_t invalid_argument = 0x80070057;
			if (call[1])
				call.store_pointer(call[1], 0);
			call.ret(call[1] ? 0 : invalid_argument);
		});
		registry.add("NetFreeAadJoinInformation", 1, [](ApiCall &) {});
	}

	void add_empty_lists()
	{
		const auto none = [](ApiCall &, RecordBlock &) { return 0U; };
		give("NetShareEnum", 7, 2, true, none);
		give("NetConnectionEnum", 8, 3, true, none);
		give("NetFileEnum", 9, 4, true, none);
		give("NetSessionEnum", 9, 4, true, none);
		give("NetUseEnum", 7, 2, true, none);
		give("NetWkstaTransportEnum", 7, 2, true, none);
		// The drives by their letters, three characters each.
		give("NetServerDiskEnum", 7, 2, true, [](ApiCall &, RecordBlock &block) {
			block.half(u'C').half(u':').half(0).end();
			return 0U;
		});
	}

	void add_refusals()
	{
		struct Refusal {
			const char *name;
			uint32_t arguments, status;
		};
		// Accounts, groups and shares are the host's to change; what is asked for by name is not there.
		static constexpr Refusal refusals[] = {{"NetUserAdd", 4, error_access_denied}, {"NetUserDel", 2, error_access_denied}, {"NetUserSetInfo", 5, error_access_denied},
			{"NetUserChangePassword", 4, error_access_denied}, {"NetUserModalsSet", 4, error_access_denied}, {"NetGroupAdd", 4, error_access_denied},
			{"NetGroupAddUser", 3, error_access_denied}, {"NetGroupDel", 2, error_access_denied}, {"NetGroupDelUser", 3, error_access_denied},
			{"NetGroupSetInfo", 5, error_access_denied}, {"NetGroupSetUsers", 5, error_access_denied}, {"NetLocalGroupAdd", 4, error_access_denied},
			{"NetLocalGroupAddMembers", 5, error_access_denied}, {"NetLocalGroupDel", 2, error_access_denied}, {"NetLocalGroupDelMembers", 5, error_access_denied},
			{"NetLocalGroupSetInfo", 5, error_access_denied}, {"NetLocalGroupSetMembers", 5, error_access_denied}, {"NetServerSetInfo", 4, error_access_denied},
			{"NetServerComputerNameAdd", 3, error_access_denied}, {"NetServerComputerNameDel", 2, error_access_denied}, {"NetShareAdd", 4, error_access_denied},
			{"NetShareSetInfo", 5, error_access_denied}, {"NetWkstaSetInfo", 4, error_access_denied}, {"NetWkstaTransportAdd", 4, error_access_denied},
			{"NetWkstaTransportDel", 3, error_access_denied}, {"NetShareDel", 3, share_not_found}, {"NetShareGetInfo", 4, share_not_found}, {"NetShareCheck", 3, not_shared},
			{"NetSessionDel", 3, session_not_found}, {"NetSessionGetInfo", 5, session_not_found}, {"NetFileGetInfo", 4, file_not_found}, {"NetFileClose", 2, file_not_found},
			{"NetUseGetInfo", 4, error_not_connected}, {"NetUseDel", 3, error_not_connected}, {"NetUseAdd", 4, error_bad_network_path}, {"NetServerEnum", 9, no_browser_servers},
			{"NetMessageBufferSend", 5, error_not_supported}, {"NetMessageNameAdd", 2, error_not_supported}, {"NetMessageNameDel", 2, error_not_supported},
			{"NetMessageNameEnum", 7, error_not_supported}, {"NetStatisticsGet", 5, error_not_supported}, {"NetValidatePasswordPolicy", 5, error_not_supported},
			{"NetValidatePasswordPolicyFree", 1, 0}};
		for (const auto &refusal : refusals)
			registry.add(refusal.name, refusal.arguments, [status = refusal.status](ApiCall &call) { call.ret(status); });
		// NetBIOS has no adapter here: the control block and the call both say so.
		registry.add("Netbios", 1, [](ApiCall &call) {
			constexpr uint8_t not_there = 0x34;
			if (call[0])
				call.store<uint8_t>(call[0] + 1, not_there);
			call.ret(not_there);
		});
	}

	ApiRegistry &registry;
	KernelContext &context;
};

}

void register_network_accounts_api(ApiRegistry &registry, KernelContext &context)
{
	NetworkAccounts(registry, context).add_all();
}

}
