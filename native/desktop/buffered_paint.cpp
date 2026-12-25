#include "api.h"

#include <algorithm>
#include <memory>

// Buffered painting (uxtheme): a program draws a rectangle of its window off the screen and shows it whole.

namespace raven {

namespace {

constexpr uint32_t s_ok = 0, e_invalidarg = 0x80070057, e_fail = 0x80004005;

struct PaintBuffer {
	uint64_t target = 0, dc = 0, bitmap = 0, bits = 0;
	DesktopRect rect{};
	// The BLENDFUNCTION the buffer goes to the target with; without one it is copied.
	std::optional<uint32_t> blend{};
};

struct PaintBuffers {
	uint64_t next = 0x7b000010;
	std::map<uint64_t, PaintBuffer> open;
	PaintBuffer *find(uint64_t handle)
	{
		const auto found = open.find(handle);
		return found == open.end() ? nullptr : &found->second;
	}
};

DesktopRect read_rect(const ApiCall &call, uint64_t address)
{
	return {call.load<int32_t>(address), call.load<int32_t>(address + 4), call.load<int32_t>(address + 8), call.load<int32_t>(address + 12)};
}

}

void NativeDesktop::register_buffered_paint(ApiRegistry &registry)
{
	const auto buffers = std::make_shared<PaintBuffers>();
	const auto run = [&registry](const ApiCall &call, std::string_view name, std::vector<uint64_t> words) {
		auto part = call.with(std::move(words));
		registry.handler(name)(part);
		return part.result;
	};
	// Every pixel of a part of the buffer, given in the coordinates of the target; the whole buffer without a rectangle.
	const auto each_pixel = [this](const PaintBuffer &buffer, const std::optional<DesktopRect> &part, const auto &change) {
		auto *bitmap = objects.bitmap(buffer.bitmap);
		if (!bitmap || bitmap->depth != 32)
			return;
		const auto area = part.value_or(buffer.rect);
		const auto pixels = bitmap->pixels();
		const int64_t left = std::max<int64_t>(0, int64_t(area.left) - buffer.rect.left), top = std::max<int64_t>(0, int64_t(area.top) - buffer.rect.top);
		const int64_t right = std::min<int64_t>(bitmap->width, int64_t(area.right) - buffer.rect.left);
		const int64_t bottom = std::min<int64_t>(bitmap->height, int64_t(area.bottom) - buffer.rect.top);
		for (int64_t y = top; y < bottom; ++y)
			for (int64_t x = left; x < right; ++x)
				change(&pixels[(size_t(bitmap->top_down ? y : bitmap->height - 1 - y) * bitmap->width + size_t(x)) * 4]);
	};
	registry.add("BufferedPaintInit", 0, [](ApiCall &call) { call.ret(s_ok); });
	registry.add("BufferedPaintUnInit", 0, [](ApiCall &call) { call.ret(s_ok); });
	// BeginBufferedPaint(target, rectangle, format, BP_PAINTPARAMS, dc): the context draws in the coordinates of the target.
	registry.add("BeginBufferedPaint", 5, [=, this](ApiCall &call) {
		constexpr uint32_t mono = 3, erase = 1;
		if (call[4])
			call.store_pointer(call[4], 0);
		const uint32_t format = call.u32(2);
		if (!call[1] || !call[4] || format > mono || !objects.dc(call[0])) {
			call.ret(0);
			return;
		}
		PaintBuffer buffer{.target = call[0], .rect = read_rect(call, call[1])};
		if (buffer.rect.right <= buffer.rect.left || buffer.rect.bottom <= buffer.rect.top) {
			call.ret(0);
			return;
		}
		uint32_t flags = 0;
		uint64_t excluded = 0;
		if (call[3]) {
			const auto width = call.pointer_width();
			flags = call.load<uint32_t>(call[3] + 4);
			excluded = call.load_pointer(call[3] + 8);
			if (const auto blend = call.load_pointer(call[3] + 8 + width))
				buffer.blend = call.load<uint32_t>(blend);
		}
		const auto columns = uint32_t(buffer.rect.right - buffer.rect.left), rows = uint32_t(buffer.rect.bottom - buffer.rect.top);
		buffer.dc = create_dc(call[0]);
		if (buffer.dc)
			buffer.bitmap = allocate_dib(columns, rows, format == mono ? 1 : 32, format >= 2, format == mono ? std::vector<uint32_t>{0, 0xffffff} : std::vector<uint32_t>(), 0, 0);
		if (!buffer.bitmap) {
			if (buffer.dc)
				delete_dc(buffer.dc);
			call.ret(0);
			return;
		}
		buffer.bits = objects.bitmap(buffer.bitmap)->address;
		select(buffer.dc, buffer.bitmap);
		if (flags & erase)
