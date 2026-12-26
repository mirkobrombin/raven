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

// The ranges that touch the new one become one with it.
std::vector<Range> with_range(std::vector<Range> ranges, Range added)
{
	std::erase_if(ranges, [&](const auto &range) {
		if (range.first > added.last || added.first > range.last)
			return false;
		added = {std::min(range.first, added.first), std::max(range.last, added.last)};
		return true;
	});
	ranges.push_back(added);
	std::sort(ranges.begin(), ranges.end(), [](const auto &one, const auto &other) { return one.first < other.first; });
	return ranges;
}

std::vector<Range> without_range(const std::vector<Range> &ranges, Range taken)
{
	std::vector<Range> left;
	for (const auto &range : ranges) {
		if (range.first > taken.last || taken.first > range.last) {
			left.push_back(range);
			continue;
		}
		if (range.first < taken.first)
			left.push_back({range.first, taken.first - 1});
		if (range.last > taken.last)
			left.push_back({taken.last + 1, range.last});
	}
	return left;
}

// The numbers of a range take two words each in a 32-bit program; what comes after them starts at another word.
uint64_t number_at(ApiCall &call, size_t word)
{
	return call.pointer_width() == 8 ? call[word] : call.u32(word) | uint64_t(call.u32(word + 1)) << 32;
}

void register_ranges(ApiRegistry &registry)
{
	const auto lists = std::make_shared<RangeLists>();
	registry.add("CM_Create_Range_List", 2, [lists](ApiCall &call) {
		if (!call[0] || call.u32(1)) {
			call.ret(call[0] ? invalid_flag : invalid_pointer);
			return;
		}
		call.store_pointer(call[0], lists->make());
		call.ret(success);
	});
	registry.add("CM_Free_Range_List", 2, [lists](ApiCall &call) { call.ret(lists->drop(call[0]) ? success : invalid_list); });
	enum class Work { add, remove, test };
	for (const auto &[name, work] : {std::pair("CM_Add_Range", Work::add), std::pair("CM_Delete_Range", Work::remove), std::pair("CM_Test_Range_Available", Work::test)})
		registry.add(name, 6, [lists, work](ApiCall &call) {
			const bool wide = call.pointer_width() == 8;
			const Range range{number_at(call, 0), number_at(call, wide ? 1 : 2)};
			const auto list = call[wide ? 2 : 4];
			const auto ranges = lists->get(list);
			if (!ranges || range.first > range.last) {
				call.ret(ranges ? invalid_range : invalid_list);
				return;
			}
			// A range may be added on the condition that it is free.
			const bool ask = work == Work::test || (work == Work::add && call.u32(wide ? 3 : 5) & 1);
			if (ask && meets(*ranges, range)) {
				call.ret(failure);
				return;
			}
			if (work != Work::test)
				lists->set(list, work == Work::add ? with_range(*ranges, range) : without_range(*ranges, range));
			call.ret(success);
		});
	const auto give = [](ApiCall &call, const std::vector<Range> &ranges, size_t place, uint64_t list, uint64_t first, uint64_t last, uint64_t element) {
		if (place >= ranges.size()) {
			call.ret(failure);
			return;
		}
		call.store<uint64_t>(first, ranges[place].first);
		call.store<uint64_t>(last, ranges[place].last);
		call.store_pointer(element, list + place + 1);
		call.ret(success);
	};
	registry.add("CM_First_Range", 5, [lists, give](ApiCall &call) {
		const auto ranges = lists->get(call[0]);
		if (!ranges || !call[1] || !call[2] || !call[3])
			call.ret(ranges ? invalid_pointer : invalid_list);
		else
			give(call, *ranges, 0, call[0], call[1], call[2], call[3]);
	});
	registry.add("CM_Next_Range", 4, [lists, give](ApiCall &call) {
		if (!call[0] || !call[1] || !call[2]) {
			call.ret(invalid_pointer);
			return;
		}
		const auto element = call.load_pointer(call[0]);
		const auto list = element & ~uint64_t(RangeLists::step - 1);
		if (const auto ranges = lists->get(list))
			give(call, *ranges, size_t(element - list), list, call[1], call[2], call[0]);
		else
			call.ret(invalid_list);
	});
	registry.add("CM_Find_Range", 10, [lists](ApiCall &call) {
		// CM_Find_Range(first, start, length, alignment, end, list, flags): the first free place of that length.
		const bool wide = call.pointer_width() == 8;
		const auto start = number_at(call, 1), alignment = number_at(call, wide ? 3 : 4), end = number_at(call, wide ? 4 : 6);
		const uint64_t length = call.u32(wide ? 2 : 3);
		const auto ranges = lists->get(call[wide ? 5 : 8]);
		if (!call[0] || !ranges || !length) {
			call.ret(!call[0] ? invalid_pointer : ranges ? invalid_range : invalid_list);
			return;
		}
		// The alignment is a mask: the bits that are clear must be clear in the start.
		const uint64_t unit = ~alignment + 1 ? ~alignment + 1 : 1;
		for (uint64_t at = (start + unit - 1) / unit * unit; at >= start && at + length - 1 >= at && at + length - 1 <= end;) {
			const Range wanted{at, at + length - 1};
			const auto taken = std::find_if(ranges->begin(), ranges->end(), [&](const auto &range) { return range.first <= wanted.last && wanted.first <= range.last; });
			if (taken == ranges->end()) {
				call.store<uint64_t>(call[0], at);
				call.ret(success);
				return;
			}
			if (taken->last >= end)
				break;
			at = (taken->last + unit) / unit * unit;
		}
		call.ret(failure);
	});
	registry.add("CM_Dup_Range_List", 3, [lists](ApiCall &call) {
		const auto from = lists->get(call[0]);
		call.ret(from && lists->set(call[1], *from) ? success : invalid_list);
	});
	registry.add("CM_Invert_Range_List", 5, [lists](ApiCall &call) {
		const auto from = lists->get(call[0]);
		std::vector<Range> rest{{0, number_at(call, 2)}};
		for (size_t index = 0; from && index < from->size(); ++index)
			rest = without_range(rest, (*from)[index]);
		call.ret(from && lists->set(call[1], std::move(rest)) ? success : invalid_list);
	});
	for (const bool both : {false, true})
		registry.add(both ? "CM_Intersect_Range_List" : "CM_Merge_Range_List", 4, [lists, both](ApiCall &call) {
			const auto one = lists->get(call[0]), other = lists->get(call[1]);
			if (!one || !other || !lists->get(call[2])) {
				call.ret(invalid_list);
				return;
			}
			// The result goes to a list of its own.
			if (call.u32(2) == call.u32(0) || call.u32(2) == call.u32(1)) {
				call.ret(failure);
				return;
			}
			std::vector<Range> made = both ? std::vector<Range>() : *one;
			for (const auto &range : *other) {
				if (!both)
					made = with_range(std::move(made), range);
				for (size_t index = 0; both && index < one->size(); ++index)
					if (const Range shared{std::max((*one)[index].first, range.first), std::min((*one)[index].last, range.last)}; shared.first <= shared.last)
						made = with_range(std::move(made), shared);
			}
			lists->set(call[2], std::move(made));
			call.ret(success);
		});
}

}

void register_device_resources_api(ApiRegistry &registry, const Nodes &nodes)
{
	register_sets(registry, nodes, "", 0);
	register_sets(registry, nodes, "_Ex", 1);
	registry.add("CM_Free_Log_Conf_Handle", 1, [](ApiCall &call) { call.ret(invalid_set); });
	registry.add("CM_Free_Res_Des_Handle", 1, [](ApiCall &call) { call.ret(invalid_resource); });
	registry.add("CM_Free_Resource_Conflict_Handle", 1, [](ApiCall &call) { call.ret(invalid_conflicts); });
	registry.add("CM_Get_Resource_Conflict_Count", 2, [](ApiCall &call) { call.ret(invalid_conflicts); });
	for (const char *name : {"CM_Get_Resource_Conflict_DetailsA", "CM_Get_Resource_Conflict_DetailsW"})
		registry.add(name, 3, [](ApiCall &call) { call.ret(invalid_conflicts); });
	registry.add("CM_Query_Resource_Conflict_List", 7, [nodes](ApiCall &call) {
		call.ret(!call[0] ? invalid_pointer : nodes->find(*nodes->devices(), call.u32(1)) ? not_there : invalid_node);
	});
	register_ranges(registry);
}

}
