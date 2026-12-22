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

	void open_collection(uint8_t type)
	{
		HidCollection made;
		made.type = type;
		if (!locals.usages.empty())
			made.usage_page = locals.usages[0].page, made.usage = locals.usages[0].low;
		if (depth.empty()) {
			layouts.emplace_back();
			layouts.back().usage_page = made.usage_page;
			layouts.back().usage = made.usage;
			bits.clear();
			next_data = {};
		} else {
			// The newest child comes first among its siblings.
			auto &parent = layouts.back().collections[depth.back()];
			made.parent = depth.back();
			made.sibling = parent.child;
			parent.child = uint16_t(layouts.back().collections.size());
			++parent.children;
		}
		depth.push_back(uint16_t(layouts.back().collections.size()));
		layouts.back().collections.push_back(made);
	}

	bool close_collection()
	{
		if (depth.empty())
			return false;
		depth.pop_back();
		return true;
	}

	bool add_controls(HidReportKind kind, uint32_t field)
	{
		const auto place = size_t(kind);
		if (depth.empty() || globals.size > 0x10000 || globals.count > 0x10000 || uint64_t(globals.size) * globals.count > 0x80000)
			return false;
		auto &layout = layouts.back();
		auto &used = bits[{place, globals.report}];
		const uint32_t start = 8 + used;
		used += globals.size * globals.count;
		layout.length[place] = std::max(layout.length[place], uint16_t(std::min<uint32_t>((used + 7) / 8 + 1, 0xffff)));
		// Constants and fields without a usage fill up the space between the others.
		if (field & 1 || locals.usages.empty() || !globals.count || !globals.size)
			return true;
		HidControl control;
		control.report = globals.report;
		control.size = uint16_t(globals.size);
		control.field = field;
		control.collection = depth.back();
		control.logical_low = globals.logical_low, control.logical_high = globals.logical_high;
		control.physical_low = globals.physical_low, control.physical_high = globals.physical_high;
		control.unit = globals.unit, control.exponent = globals.exponent;
		control.strings = locals.strings, control.designators = locals.designators;
		control.string_low = locals.string_low, control.string_high = locals.string_high;
		control.designator_low = locals.designator_low, control.designator_high = locals.designator_high;
		const bool variable = field & 2;
		control.button = !variable || globals.size == 1;
		uint32_t left = globals.count, bit = start;
		for (size_t index = 0; index < locals.usages.size() && left; ++index) {
			const auto &usage = locals.usages[index];
			control.usage_page = usage.page, control.usage_low = usage.low, control.usage_high = usage.high;
			control.range = usage.range && usage.high > usage.low;
			control.bit = bit;
			control.count = uint16_t(left);
			// In an array every usage may be in every place; otherwise each value has the next usage, and the last usage has all that is left.
			if (variable) {
				const bool last = index + 1 == locals.usages.size();
				control.count = uint16_t(last && !control.range ? left : std::min<uint32_t>(left, control.values()));
				if (control.range)
					control.usage_high = uint16_t(usage.low + control.count - 1), control.range = control.count > 1;
				left -= control.count;
				bit += control.count * globals.size;
			}
			control.data = next_data[place];
			next_data[place] = uint16_t(next_data[place] + control.values());
			layout.controls[place].push_back(control);
			if (layout.controls[place].size() > most_controls)
				return false;
		}
		return true;
	}

	Globals globals;
	Locals locals;
	std::vector<Globals> saved;
	std::vector<HidLayout> layouts;
	// The collections that are open, by their places in the layout.
	std::vector<uint16_t> depth;
	std::map<std::pair<size_t, uint8_t>, uint32_t> bits;
	std::array<uint16_t, 3> next_data{};
	bool numbered = false;
};

class Writer {
public:
	template<typename Value> Writer &put(Value value)
	{
		const auto at = bytes.size();
		bytes.resize(at + sizeof value);
		std::memcpy(bytes.data() + at, &value, sizeof value);
		return *this;
	}
	Writer &skip(size_t count)
	{
		bytes.resize(bytes.size() + count);
		return *this;
	}
	std::vector<uint8_t> bytes;
};

void write_control(Writer &writer, const HidControl &control)
{
	const uint32_t bits = uint32_t(control.size) * control.count;
	const auto end = uint16_t((control.bit + bits + 7) / 8);
	writer.put(control.usage_page).put(control.report).put(uint8_t(control.bit % 8)).put(control.size).put(control.count).put(uint16_t(control.bit / 8)).put(uint16_t(bits));
	writer.put(control.field).put(end).put(control.collection);
}

}

std::vector<uint8_t> HidLayout::preparsed() const
{
	Writer writer;
	for (const char letter : {'H', 'i', 'd', 'P', ' ', 'K', 'D', 'R'})
		writer.put(letter);
	writer.put(usage).put(usage_page).skip(4);
	uint16_t first = 0;
	for (size_t kind = 0; kind < controls.size(); ++kind) {
		const auto count = uint16_t(controls[kind].size());
		writer.put(first).put(count).put(uint16_t(first + count)).put(length[kind]);
		first = uint16_t(first + count);
	}
	writer.put(uint16_t(first * 104)).put(uint16_t(collections.size()));
	for (const auto &list : controls)
		for (const auto &control : list) {
			write_control(writer, control);
			const auto &owner = collections.at(control.collection);
			writer.put(owner.usage_page).put(owner.usage);
			// Whether it is an array, a button, absolute, a range, and has ranges of strings and of designators.
			writer.put(uint8_t((control.field & 2 ? 0 : 1) | (control.button ? 4 : 0) | (control.field & 4 ? 0 : 8) | (control.range ? 0x10 : 0) | (control.strings ? 0x40 : 0) |
				(control.designators ? 0x80 : 0)));
			writer.skip(3 + 32);
			writer.put(control.usage_low).put(control.usage_high).put(control.string_low).put(control.string_high).put(control.designator_low).put(control.designator_high);
			writer.put(control.data).put(uint16_t(control.data + control.values() - 1));
			if (control.button)
				writer.put(control.logical_low).put(control.logical_high).skip(12);
			else
				writer.put(uint32_t(control.field >> 6 & 1)).put(control.logical_low).put(control.logical_high).put(control.physical_low).put(control.physical_high);
			writer.put(control.unit).put(control.exponent);
		}
	for (const auto &collection : collections)
		writer.put(collection.usage).put(collection.usage_page).put(collection.parent).put(collection.children).put(collection.sibling).put(collection.child).put(uint32_t(collection.type));
	return std::move(writer.bytes);
}

std::optional<HidLayout> parse_hid_report(std::span<const uint8_t> descriptor)
{
	return Parser().parse(descriptor);
}

}
