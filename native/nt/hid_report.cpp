#include "hid_report.h"

#include <algorithm>
#include <cstring>
#include <map>

namespace raven {

namespace {

constexpr size_t most_controls = 4096;

struct Globals {
	uint16_t page = 0;
	int32_t logical_low = 0, logical_high = 0, physical_low = 0, physical_high = 0;
	uint32_t unit = 0, exponent = 0, size = 0, count = 0;
	uint8_t report = 0;
};

struct UsageRange {
	uint16_t page, low, high;
	bool range;
};

struct Locals {
	std::vector<UsageRange> usages;
	std::optional<uint32_t> low;
	uint16_t string_low = 0, string_high = 0, designator_low = 0, designator_high = 0;
	bool strings = false, designators = false;
};

class Parser {
public:
	std::optional<HidLayout> parse(std::span<const uint8_t> bytes)
	{
		for (size_t at = 0; at < bytes.size();) {
			const uint8_t head = bytes[at++];
			// Long items have no meaning yet and tell their own length.
			if (head == 0xfe) {
				if (at >= bytes.size())
					return std::nullopt;
				at += 2 + size_t(bytes[at]);
				continue;
			}
			const size_t size = (head & 3) == 3 ? 4 : head & 3;
			if (size > bytes.size() - at)
				return std::nullopt;
			uint32_t value = 0;
			for (size_t index = 0; index < size; ++index)
				value |= uint32_t(bytes[at + index]) << index * 8;
			at += size;
			if (!item(head >> 2 & 3, head >> 4, value, size))
				return std::nullopt;
		}
		if (!depth.empty() || layouts.empty())
			return std::nullopt;
		auto chosen = std::find_if(layouts.begin(), layouts.end(), [](const auto &layout) { return layout.controller(); });
		if (chosen == layouts.end())
			chosen = layouts.begin();
		chosen->numbered = numbered;
		return std::move(*chosen);
	}

private:
	static int32_t extended(uint32_t value, size_t size)
	{
		return size == 1 ? int8_t(value) : size == 2 ? int16_t(value) : int32_t(value);
	}

	bool item(uint8_t type, uint8_t tag, uint32_t value, size_t size)
	{
		if (type == 0)
			return main_item(tag, value);
		if (type == 1)
			return global_item(tag, value, size);
		if (type == 2)
			local_item(tag, value, size);
		return true;
	}

	bool main_item(uint8_t tag, uint32_t value)
	{
		bool good = true;
		if (tag == 8 || tag == 9 || tag == 11)
			good = add_controls(tag == 8 ? HidReportKind::input : tag == 9 ? HidReportKind::output : HidReportKind::feature, value);
		else if (tag == 10)
			open_collection(uint8_t(value));
		else if (tag == 12)
			good = close_collection();
		locals = {};
		return good;
	}

	bool global_item(uint8_t tag, uint32_t value, size_t size)
	{
		switch (tag) {
		case 0: globals.page = uint16_t(value); break;
		case 1: globals.logical_low = extended(value, size); break;
		case 2:
			// A maximum below its minimum was meant without a sign.
			globals.logical_high = extended(value, size);
			if (globals.logical_low >= 0 && globals.logical_high < 0 && size < 4)
				globals.logical_high = int32_t(value);
			break;
		case 3: globals.physical_low = extended(value, size); break;
		case 4:
			globals.physical_high = extended(value, size);
			if (globals.physical_low >= 0 && globals.physical_high < 0 && size < 4)
				globals.physical_high = int32_t(value);
			break;
		case 5: globals.exponent = value; break;
		case 6: globals.unit = value; break;
		case 7: globals.size = value; break;
		case 8:
			if (!value || value > 255)
				return false;
			globals.report = uint8_t(value);
			numbered = true;
			break;
		case 9: globals.count = value; break;
		case 10: saved.push_back(globals); return saved.size() < 64;
		case 11:
			if (saved.empty())
				return false;
			globals = saved.back();
			saved.pop_back();
			break;
		default: break;
		}
		return true;
	}

	void local_item(uint8_t tag, uint32_t value, size_t size)
	{
		const uint16_t page = size == 4 ? uint16_t(value >> 16) : globals.page;
		switch (tag) {
		case 0: locals.usages.push_back({page, uint16_t(value), uint16_t(value), false}); break;
		case 1: locals.low = value; break;
		case 2:
			if (locals.low && uint16_t(value) >= uint16_t(*locals.low))
				locals.usages.push_back({page, uint16_t(*locals.low), uint16_t(value), true});
			locals.low.reset();
			break;
		case 3: locals.designator_low = locals.designator_high = uint16_t(value); break;
		case 4: locals.designator_low = uint16_t(value); break;
		case 5: locals.designator_high = uint16_t(value), locals.designators = true; break;
		case 7: locals.string_low = locals.string_high = uint16_t(value); break;
		case 8: locals.string_low = uint16_t(value); break;
		case 9: locals.string_high = uint16_t(value), locals.strings = true; break;
		default: break;
		}
	}
