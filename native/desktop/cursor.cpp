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

uint64_t NativeDesktop::load_cursor(uint64_t instance, uint64_t name, uint32_t width, uint32_t height, bool shared)
{
	if (!instance) {
		if (name >= 32512 && name < 32512 + desktop_stock_cursor_count)
			return desktop_stock_cursor + (name - 32512);
		environment.set_last_error(1813);
		return 0;
	}
	auto resource = resources.view(instance, cursor_group_resource, name);
	const bool animated = !resource;
	if (!animated) {
		std::vector<IconEntry> entries;
		try {
			entries = decode_cursor_group(process.read_memory(resource->address, resource->size));
		} catch (const std::runtime_error &) {
			environment.set_last_error(13);
			return 0;
		}
		const auto chosen = width && height ? lookup_icon(entries, width, height, objects.display(), false) : entries.front().id;
		resource = resources.view(instance, cursor_resource, chosen, uint16_t(resource->language));
	} else {
		resource = resources.view(instance, animated_cursor_resource, name);
	}
	if (!resource)
		return 0;
	auto bytes = process.read_memory(resource->address, resource->size);
	if (shared) {
		const auto found = shared_cursors.find(resource->address);
		if (found != shared_cursors.end() && found->second.resource == bytes && std::as_const(objects).icon(found->second.handle))
			return found->second.handle;
	}
	const auto handle = animated ? cursor_from_file(bytes, width, height, shared)
		: create(std::array<uint64_t, 7>{resource->address, resource->size, 0, 0x30000, width, height, shared ? 0x8000U : 0U});
	if (shared && handle)
		shared_cursors.insert_or_assign(resource->address, SharedCursor{std::move(bytes), handle});
	return handle;
}

void NativeDesktop::register_cursors(ApiRegistry &registry)
{
	const auto guarded = [](ApiCall &call, auto work) {
		try {
			call.ret(work());
		} catch (const std::bad_alloc &) {
			call.fail(8, 0);
		}
	};
	for (const bool ansi : {false, true}) {
		registry.add(ansi ? "LoadCursorA" : "LoadCursorW", 2, [=, this](ApiCall &call) {
			guarded(call, [&] { return load_cursor(call[0], resource_name(call, call[1], ansi), usual_size, usual_size, true); });
		});
		registry.add(ansi ? "LoadCursorFromFileA" : "LoadCursorFromFileW", 1, [=, this](ApiCall &call) {
			guarded(call, [&]() -> uint64_t {
				if (!call[0]) {
					environment.set_last_error(87);
					return 0;
				}
				const auto path = ansi ? from_ansi(call.narrow(call[0], 1024), system_ansi_page()) : call.wide(call[0], 1024);
				const auto file = read_host_file ? read_host_file(path) : std::nullopt;
				if (!file) {
					environment.set_last_error(2);
					return 0;
				}
				return cursor_from_file(*file, usual_size, usual_size, false);
			});
		});
	}
	registry.add("DestroyCursor", 1, [this](ApiCall &call) {
		const auto *icon = std::as_const(objects).icon(call[0]);
		if (!icon) {
			call.fail(1402, 0);
			return;
		}
		call.ret(icon->shared || objects.erase(call[0]));
	});
}

}
