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
