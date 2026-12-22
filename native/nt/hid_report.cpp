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
