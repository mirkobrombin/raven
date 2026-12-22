#include "hid_report.h"

#include <cstring>
#include <iostream>
#include <stdexcept>

using namespace raven;

static void check(bool condition, const char *message)
{
	if (!condition)
		throw std::runtime_error(message);
}

template<typename Value> static Value at(const std::vector<uint8_t> &bytes, size_t offset)
{
	Value value;
	check(offset + sizeof value <= bytes.size(), "the preparsed data is too short");
	std::memcpy(&value, bytes.data() + offset, sizeof value);
	return value;
}

int main()
{
	try {
		// A gamepad: two axes, a hat, fourteen buttons and a counter of its maker's.
		const std::vector<uint8_t> descriptor{0x05, 0x01, 0x09, 0x05, 0xa1, 0x01, 0x85, 0x01, 0x09, 0x30, 0x09, 0x31, 0x15, 0x00, 0x26, 0xff, 0x00, 0x75, 0x08, 0x95, 0x02, 0x81, 0x02,
			0x09, 0x39, 0x15, 0x00, 0x25, 0x07, 0x35, 0x00, 0x46, 0x3b, 0x01, 0x65, 0x14, 0x75, 0x04, 0x95, 0x01, 0x81, 0x42,
			0x05, 0x09, 0x19, 0x01, 0x29, 0x0e, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x0e, 0x81, 0x02,
			0x06, 0x00, 0xff, 0x09, 0x20, 0x75, 0x06, 0x95, 0x01, 0x15, 0x00, 0x25, 0x7f, 0x81, 0x02, 0xc0};
		const auto layout = parse_hid_report(descriptor);
		check(layout && layout->controller() && layout->numbered && layout->usage == 5, "the gamepad was not known");
		const auto &controls = layout->controls[0];
		check(layout->length[0] == 6 && !layout->length[1] && controls.size() == 5, "the report has another length or other controls");
		check(controls[0].usage_low == 0x30 && controls[0].bit == 8 && controls[1].usage_low == 0x31 && controls[1].bit == 16 && controls[1].logical_high == 255, "the axes are not in their places");
		check(controls[2].bit == 24 && controls[2].size == 4 && controls[2].physical_high == 315 && !controls[2].button, "the hat is not in its place");
		check(controls[3].button && controls[3].range && controls[3].usage_high == 14 && controls[3].bit == 28 && controls[3].count == 14 && controls[3].data == 3, "the buttons are not a range");
		check(controls[4].usage_page == 0xff00 && controls[4].bit == 42 && controls[4].data == 17, "the counter is not after the buttons");
		const auto preparsed = layout->preparsed();
		check(preparsed.size() == 44 + 5 * 104 + 16 && !std::memcmp(preparsed.data(), "HidP KDR", 8), "the preparsed data has another size");
		check(at<uint16_t>(preparsed, 8) == 5 && at<uint16_t>(preparsed, 10) == 1 && at<uint16_t>(preparsed, 18) == 5 && at<uint16_t>(preparsed, 22) == 6, "the preparsed data starts otherwise");
		check(at<uint16_t>(preparsed, 40) == 520 && at<uint16_t>(preparsed, 42) == 1, "the collections are not after the controls");
		// The buttons' record: the page, the report, the bit in its byte, the byte, and what kind it is.
		const size_t buttons = 44 + 3 * 104;
		check(at<uint16_t>(preparsed, buttons) == 9 && preparsed[buttons + 2] == 1 && preparsed[buttons + 3] == 4 && at<uint16_t>(preparsed, buttons + 8) == 3, "the buttons' record is wrong");
		check(preparsed[buttons + 24] == 0x1c && at<uint16_t>(preparsed, buttons + 60) == 1 && at<uint16_t>(preparsed, buttons + 62) == 14, "the buttons' usages are wrong");
		check(at<uint32_t>(preparsed, 44 + 2 * 104 + 76) == 1 && at<int32_t>(preparsed, 44 + 2 * 104 + 92) == 315, "the hat has no rest position");
		// A keyboard: its row of keys is an array, where every usage may be in every place.
		const std::vector<uint8_t> keyboard{0x05, 0x01, 0x09, 0x06, 0xa1, 0x01, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x15, 0x00, 0x25, 0x65, 0x75, 0x08, 0x95, 0x06, 0x81, 0x00, 0xc0};
		const auto keys = parse_hid_report(keyboard);
		check(keys && !keys->controller() && keys->length[0] == 7 && keys->controls[0].size() == 1 && keys->controls[0][0].button && keys->controls[0][0].count == 6, "the row of keys is wrong");
		check(!parse_hid_report({}) && !parse_hid_report(std::span(descriptor).first(20)), "a descriptor that ends early was taken");
		const std::vector<uint8_t> closed{0xc0};
		check(!parse_hid_report(closed), "a collection that was never opened was closed");
	} catch (const std::exception &error) {
		std::cerr << error.what() << '\n';
		return 1;
	}
}
