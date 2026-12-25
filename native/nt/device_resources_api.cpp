#include "device_nodes.h"

#include <array>

// The resources of devices and the lists of ranges of cfgmgr32.dll. No device here has resources of its own to tell of, as the host deals
// with them: there are no sets of them, and no conflicts.

namespace raven {

namespace {

constexpr uint32_t invalid_resource = 6, invalid_set = 7, no_more_sets = 0xe, invalid_list = 0x11, invalid_range = 0x12, not_there = 0x34, access_denied = 0x33,
	invalid_conflicts = 0x39;

void register_sets(ApiRegistry &registry, const Nodes &nodes, const std::string &end, uint32_t more)
{
	// The functions about sets are not there for a 32-bit program on a 64-bit system.
	registry.add("CM_Get_First_Log_Conf" + end, 3 + more, [nodes](ApiCall &call) {
		if (!nodes->find(*nodes->devices(), call.u32(1))) {
			call.ret(invalid_node);
			return;
		}
		if (call[0])
			call.store_pointer(call[0], 0);
		call.ret(call.pointer_width() == 4 ? not_there : no_more_sets);
	});
	registry.add("CM_Add_Empty_Log_Conf" + end, 4 + more, [nodes](ApiCall &call) {
		const auto tree = nodes->devices();
		const auto *device = nodes->find(*tree, call.u32(1));
		call.ret(!device || device == &tree->front() ? invalid_node : access_denied);
	});
	// Without a set there is none to follow it, and nothing in it.
	static constexpr std::array<std::tuple<const char *, uint32_t, uint32_t>, 11> without{{{"CM_Get_Next_Log_Conf", 3, invalid_set},
		{"CM_Get_Log_Conf_Priority", 3, invalid_set}, {"CM_Free_Log_Conf", 2, invalid_set}, {"CM_Add_Res_Des", 6, invalid_set},
		{"CM_Get_Next_Res_Des", 5, invalid_resource}, {"CM_Get_Res_Des_Data_Size", 3, invalid_resource}, {"CM_Get_Res_Des_Data", 4, invalid_resource},
		{"CM_Free_Res_Des", 3, invalid_resource}, {"CM_Modify_Res_Des", 6, invalid_resource}, {"CM_Detect_Resource_Conflict", 6, invalid_resource},
		{"CM_Query_Arbitrator_Free_Size", 4, not_there}}};
	for (const auto &[name, words, answer] : without)
		registry.add(name + end, words + more, [answer](ApiCall &call) { call.ret(answer); });
	registry.add("CM_Query_Arbitrator_Free_Data" + end, 5 + more, [](ApiCall &call) { call.ret(not_there); });
}

struct Range {
	uint64_t first, last;
};

// The lists of ranges, which programs know by a number. A range of a list is the number of the list and its place there.
class RangeLists {
public:
	static constexpr uint32_t step = 0x10000;
	uint32_t make()
	{
		const std::lock_guard hold(guard);
		uint32_t number = step;
		while (lists.contains(number))
			number += step;
		lists.try_emplace(number);
		return number;
	}
	std::optional<std::vector<Range>> get(uint64_t list)
	{
		const std::lock_guard hold(guard);
		const auto found = lists.find(uint32_t(list));
		return found == lists.end() ? std::nullopt : std::optional(found->second);
	}
	bool set(uint64_t list, std::vector<Range> ranges)
	{
		const std::lock_guard hold(guard);
		const auto found = lists.find(uint32_t(list));
		if (found == lists.end())
			return false;
		found->second = std::move(ranges);
		return true;
	}
	bool drop(uint64_t list)
	{
		const std::lock_guard hold(guard);
		return lists.erase(uint32_t(list)) != 0;
	}

private:
	std::mutex guard;
	std::map<uint32_t, std::vector<Range>> lists;
};

bool meets(const std::vector<Range> &ranges, Range wanted)
{
	return std::any_of(ranges.begin(), ranges.end(), [&](const auto &range) { return range.first <= wanted.last && wanted.first <= range.last; });
}
