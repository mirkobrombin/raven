#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

// The report descriptor of a human interface device, as the HID specification of the USB forum defines it, read into the controls it
// describes, and written as the preparsed data the HidP functions work on.

namespace raven {

enum class HidReportKind : uint8_t { input, output, feature };

// One control, or a row of controls with usages that follow one another or choose from a range.
struct HidControl {
	uint16_t usage_page = 0, usage_low = 0, usage_high = 0;
	uint8_t report = 0;
	// Where the first bit is, counted from the start of the report with its number, and the size of each value and how many there are.
	uint32_t bit = 0;
	uint16_t size = 0, count = 0;
	// The bits of the main item: constant, variable, relative and the rest.
	uint32_t field = 0;
	uint16_t collection = 0;
	bool range = false, button = false;
	uint16_t string_low = 0, string_high = 0, designator_low = 0, designator_high = 0;
	bool strings = false, designators = false;
	// The number of the first of its values among those of its kind of report.
	uint16_t data = 0;
	int32_t logical_low = 0, logical_high = 0, physical_low = 0, physical_high = 0;
	uint32_t unit = 0, exponent = 0;
	uint16_t values() const { return range ? uint16_t(usage_high - usage_low + 1) : 1; }
};

struct HidCollection {
	uint16_t usage_page = 0, usage = 0, parent = 0, children = 0, sibling = 0, child = 0;
	uint8_t type = 0;
};

struct HidLayout {
	uint16_t usage_page = 0, usage = 0;
	// Whether reports start with their number; the length of a report counts the byte of the number even when there is none.
	bool numbered = false;
	std::array<std::vector<HidControl>, 3> controls;
	std::array<uint16_t, 3> length{};
	std::vector<HidCollection> collections;
	// A joystick, a gamepad or a controller of several axes.
	bool controller() const { return usage_page == 1 && (usage == 4 || usage == 5 || usage == 8); }
	std::vector<uint8_t> preparsed() const;
};

// The first of the device's top collections that is a controller, or the first of all; nothing for a descriptor that makes no sense.
std::optional<HidLayout> parse_hid_report(std::span<const uint8_t> descriptor);

}
