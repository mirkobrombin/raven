#include "api.h"

#include "nt/text.h"

#include <algorithm>

namespace raven {

namespace {

constexpr uint32_t cursor_resource = 1, cursor_group_resource = 12, animated_cursor_resource = 21;
// What GetSystemMetrics gives for SM_CXCURSOR and SM_CYCURSOR.
constexpr uint32_t usual_size = 32;

}

std::optional<DesktopIcon> NativeDesktop::decode_cursor(const CursorBits &bits, uint32_t width, uint32_t height, uint32_t flags)
{
	auto icon = decode_icon(bits.bytes, 0, 0, flags);
	if (!icon)
		return icon;
	icon->cursor = true;
	// The point an icon shows at the mouse is its centre.
	icon->hotspot_x = bits.cursor ? bits.hotspot_x : icon->image.color.width / 2;
	icon->hotspot_y = bits.cursor ? bits.hotspot_y : icon->image.color.height / 2;
	resize_icon(*icon, width ? width : icon->image.color.width, height ? height : icon->image.color.height);
	return icon;
}

uint64_t NativeDesktop::cursor_from_file(std::span<const uint8_t> file, uint32_t width, uint32_t height, bool shared)
{
	const uint32_t flags = shared ? 0x8000 : 0;
	std::optional<DesktopIcon> icon;
	try {
		if (const auto animated = decode_animated_cursor(file)) {
			CursorPicture picture;
			std::vector<std::optional<DesktopIcon>> decoded(animated->pictures.size());
			for (const auto &step : animated->steps) {
				auto &image = decoded[step.picture];
				if (!image)
					image = decode_cursor(cursor_in_file(animated->pictures[step.picture], width, height), width, height, flags);
				if (!image)
					return 0;
				picture.frames.push_back(cursor_frame(image->image, image->hotspot_x, image->hotspot_y));
				picture.frames.back().milliseconds = step.milliseconds;
			}
			icon = std::move(decoded[animated->steps.front().picture]);
			if (picture.frames.size() > 1)
				icon->animation = std::make_shared<const CursorPicture>(std::move(picture));
		} else {
			icon = decode_cursor(cursor_in_file(file, width, height), width, height, flags);
		}
	} catch (const std::runtime_error &) {
		environment.set_last_error(13);
	}
	if (!icon)
		return 0;
	const auto handle = objects.add(std::move(*icon));
	if (!handle)
		environment.set_last_error(8);
	return handle;
}
