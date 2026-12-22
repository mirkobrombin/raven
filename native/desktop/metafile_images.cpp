#include "api.h"
#include "gdi.h"
#include "metafile_record.h"

#include <algorithm>
#include <cstdlib>

// The images and the text drawn on a metafile context, as records.

namespace raven {

namespace {

constexpr uint32_t rop_srcand = 0x8800c6, rop_srcpaint = 0xee0086;

struct Transfer {
	int32_t x, y, width, height;
};

bool uses_source(uint32_t rop)
{
	const uint32_t table = rop >> 16 & 0xff;
	return ((table >> 2 ^ table) & 0x33) != 0;
}

DesktopRect logical_rect(const Transfer &to)
{
	const auto [left, right] = std::minmax({int64_t(to.x), int64_t(to.x) + to.width});
	const auto [top, bottom] = std::minmax({int64_t(to.y), int64_t(to.y) + to.height});
	return {int32_t(left), int32_t(top), int32_t(right), int32_t(bottom)};
}

// EMR_BITBLT without an image, and the pattern transfer of 16-bit Windows.
void record_pattern(Recording &recording, const Transfer &to, uint32_t rop)
{
	const auto box = recording.cover(logical_rect(to));
	RecordFields fields;
	if (!recording.file.enhanced) {
		recording.file.add(meta_patblt, fields.u32(rop).u16(uint32_t(to.height)).u16(uint32_t(to.width)).u16(uint32_t(to.y)).u16(uint32_t(to.x)));
		return;
	}
	fields.rect(box).i32(to.x).i32(to.y).i32(to.width).i32(to.height).u32(rop).i32(0).i32(0).f32(1).f32(0).f32(0).f32(1).f32(0).f32(0);
	recording.file.add(emr_bitblt, fields.u32(recording.dc.background_color).u32(0).u32(0).u32(0).u32(0).u32(0));
}

// EMR_STRETCHBLT, EMR_ALPHABLEND and EMR_TRANSPARENTBLT are alike but for what the operation means.
void record_image(Recording &recording, uint32_t type, const Transfer &to, const RecordedImage &image, uint32_t operation)
{
	const auto box = recording.cover(logical_rect(to));
	const auto header = image.header(), bits = image.bits();
	RecordFields fields;
	if (!recording.file.enhanced) {
		fields.u32(operation).u16(uint32_t(image.height)).u16(uint32_t(image.width)).u16(0).u16(0);
		fields.u16(uint32_t(to.height)).u16(uint32_t(to.width)).u16(uint32_t(to.y)).u16(uint32_t(to.x));
		recording.file.add(meta_dibstretchblt, fields.raw(header).raw(bits));
		return;
	}
	constexpr uint32_t fixed = 108;
	fields.rect(box).i32(to.x).i32(to.y).i32(to.width).i32(to.height).u32(operation).i32(0).i32(0).f32(1).f32(0).f32(0).f32(1).f32(0).f32(0);
	fields.u32(recording.dc.background_color).u32(0).u32(fixed).u32(uint32_t(header.size())).u32(uint32_t(fixed + header.size())).u32(uint32_t(bits.size()));
	recording.file.add(type, fields.i32(image.width).i32(image.height).raw(header).raw(bits));
}

// How long the header with its colours and the pixels of a bitmap a program passes are, for so many of its rows.
struct DibSize {
	uint32_t header, bits;
};

DibSize dib_size(const ApiCall &call, uint64_t info, uint32_t usage, std::optional<uint32_t> rows = std::nullopt)
{
	const auto header = call.load<uint32_t>(info);
	if (header < 40 || header > 4096)
		throw uint32_t(87);
	const auto width = call.load<int32_t>(info + 4), height = call.load<int32_t>(info + 8);
	const uint32_t depth = call.load<uint16_t>(info + 14), compression = call.load<uint32_t>(info + 16), size = call.load<uint32_t>(info + 20);
	auto colors = call.load<uint32_t>(info + 32);
	if (depth && depth <= 8 && (!colors || colors > 1U << depth))
		colors = 1U << depth;
	if (width <= 0 || width > 1 << 20 || colors > 256)
		throw uint32_t(87);
	const uint32_t masks = compression == 3 && header == 40 ? 12 : 0, lines = rows.value_or(uint32_t(std::min<int64_t>(std::abs(int64_t(height)), 1 << 20)));
	const uint64_t bytes = compression == 0 || compression == 3 ? (uint64_t(uint32_t(width)) * depth + 31) / 32 * 4 * lines : size;
	if (bytes > 1U << 30)
		throw uint32_t(8);
	return {header + masks + colors * (usage == 1 ? 2 : 4), uint32_t(bytes)};
}

}

void NativeDesktop::register_metafile_images(ApiRegistry &registry)
{
	const auto wrap = [this, &registry](std::string_view name, uint32_t arguments, RecordBody body) {
		wrap_recorded(registry, objects, name, arguments, std::move(body));
	};
	const auto source_of = [this](const Recording &recording, uint64_t handle) -> DesktopDC & {
		auto *source = objects.dc(handle);
		// A metafile context holds records, and no pixels to read.
		if (!source || source == &recording.dc || source->recorder)
			throw uint32_t(6);
		return *source;
	};
	wrap("PatBlt", 6, [](Recording &recording) {
		const auto &call = recording.call;
		record_pattern(recording, {call.i32(1), call.i32(2), call.i32(3), call.i32(4)}, call.u32(5));
	});
	wrap("BitBlt", 9, [this, source_of](Recording &recording) {
		const auto &call = recording.call;
		const Transfer to{call.i32(1), call.i32(2), call.i32(3), call.i32(4)};
		if (!uses_source(call.u32(8))) {
			record_pattern(recording, to, call.u32(8));
			return;
		}
		record_image(recording, emr_stretchblt, to, read_image(objects, source_of(recording, call[5]), recording.dc, call.i32(6), call.i32(7), to.width, to.height),
			call.u32(8));
	});
	struct Scaled {
		const char *name;
		uint32_t type;
	};
	for (const auto &scaled : {Scaled{"StretchBlt", emr_stretchblt}, Scaled{"GdiAlphaBlend", emr_alphablend}, Scaled{"GdiTransparentBlt", emr_transparentblt}})
		wrap(scaled.name, 11, [this, source_of, type = scaled.type](Recording &recording) {
			const auto &call = recording.call;
			const Transfer to{call.i32(1), call.i32(2), call.i32(3), call.i32(4)};
			if (type == emr_stretchblt && !uses_source(call.u32(10))) {
				record_pattern(recording, to, call.u32(10));
				return;
			}
			auto image = read_image(objects, source_of(recording, call[5]), recording.dc, call.i32(6), call.i32(7), call.i32(8), call.i32(9));
			// 16-bit Windows has no such records: the pixels that are not the transparent colour go through a mask, and a blend is copied.
			if (!recording.file.enhanced && type == emr_transparentblt) {
				const uint32_t clear = color_red(call.u32(10)) << 16 | color_green(call.u32(10)) << 8 | color_blue(call.u32(10));
				auto mask = image;
				for (size_t i = 0; i < image.pixels.size(); ++i) {
					const bool shown = (image.pixels[i] & 0xffffff) != clear;
					mask.pixels[i] = shown ? 0 : 0xffffff;
					if (!shown)
						image.pixels[i] = 0;
				}
				record_image(recording, type, to, mask, rop_srcand);
				record_image(recording, type, to, image, rop_srcpaint);
				return;
			}
			record_image(recording, type, to, image, !recording.file.enhanced && type == emr_alphablend ? rop_srccopy : call.u32(10));
		});
	// MaskBlt and PlgBlt, whose records hold the mask as a second image. 16-bit Windows has neither: the image is copied, as far as its
	// place is a rectangle.
	const auto masked = [](RecordFields &fields, Recording &recording, uint32_t fixed, const RecordedImage &image, const RecordedImage &mask, int32_t x, int32_t y) {
		const auto header = image.header(), bits = image.bits();
		const auto shape = mask.pixels.empty() ? std::vector<uint8_t>() : mask.header(), shape_bits = mask.pixels.empty() ? std::vector<uint8_t>() : mask.bits();
		const auto first = uint32_t(fixed + header.size()), second = uint32_t(first + bits.size()), third = uint32_t(second + shape.size());
		fields.f32(1).f32(0).f32(0).f32(1).f32(0).f32(0).u32(recording.dc.background_color).u32(0);
		fields.u32(fixed).u32(uint32_t(header.size())).u32(first).u32(uint32_t(bits.size())).i32(x).i32(y).u32(0);
		fields.u32(shape.empty() ? 0 : second).u32(uint32_t(shape.size())).u32(shape.empty() ? 0 : third).u32(uint32_t(shape_bits.size()));
		fields.raw(header).raw(bits).raw(shape).raw(shape_bits);
	};
	wrap("MaskBlt", 12, [this, source_of, masked](Recording &recording) {
		const auto &call = recording.call;
		const Transfer to{call.i32(1), call.i32(2), call.i32(3), call.i32(4)};
		const auto image = read_image(objects, source_of(recording, call[5]), recording.dc, call.i32(6), call.i32(7), to.width, to.height);
		if (!recording.file.enhanced || !call[8]) {
			record_image(recording, emr_stretchblt, to, image, call.u32(11) & 0xffffff);
			return;
		}
		RecordFields fields;
		fields.rect(recording.cover(logical_rect(to))).i32(to.x).i32(to.y).i32(to.width).i32(to.height).u32(call.u32(11)).i32(0).i32(0);
		masked(fields, recording, 128, image, read_mask(objects, call[8], call.i32(9), call.i32(10), image.width, image.height), 0, 0);
		recording.file.add(emr_maskblt, fields);
	});
	wrap("PlgBlt", 10, [this, source_of, masked](Recording &recording) {
		const auto &call = recording.call;
		std::array<int32_t, 6> at;
		for (size_t i = 0; i < at.size(); ++i)
			at[i] = call.load<int32_t>(call[1] + i * 4);
		const auto image = read_image(objects, source_of(recording, call[2]), recording.dc, call.i32(3), call.i32(4), call.i32(5), call.i32(6));
		if (!recording.file.enhanced) {
			record_image(recording, emr_stretchblt, {at[0], at[1], at[2] - at[0], at[5] - at[1]}, image, rop_srccopy);
			return;
		}
		const int32_t last_x = at[2] + at[4] - at[0], last_y = at[3] + at[5] - at[1];
		RecordFields fields;
		fields.rect(recording.cover({std::min({at[0], at[2], at[4], last_x}), std::min({at[1], at[3], at[5], last_y}), std::max({at[0], at[2], at[4], last_x}),
			std::max({at[1], at[3], at[5], last_y})}));
		for (const auto value : at)
			fields.i32(value);
		fields.i32(0).i32(0).i32(image.width).i32(image.height);
		masked(fields, recording, 140, image, call[7] ? read_mask(objects, call[7], call.i32(8), call.i32(9), image.width, image.height) : RecordedImage{}, 0, 0);
		recording.file.add(emr_plgblt, fields);
	});
	// StretchDIBits(dc, x, y, width, height, source x, y, width, height, bits, info, usage, operation).
	wrap("StretchDIBits", 13, [](Recording &recording) {
		const auto &call = recording.call;
		const Transfer to{call.i32(1), call.i32(2), call.i32(3), call.i32(4)};
		if (!call[9] || !call[10]) {
			record_pattern(recording, to, call.u32(12));
			return;
		}
		const auto size = dib_size(call, call[10], call.u32(11));
		const auto header = call.read(call[10], size.header), bits = call.read(call[9], size.bits);
		const auto box = recording.cover(logical_rect(to));
		RecordFields fields;
		if (!recording.file.enhanced) {
			fields.u32(call.u32(12)).u16(call.u32(11)).u16(call.u32(8)).u16(call.u32(7)).u16(call.u32(6)).u16(call.u32(5));
			fields.u16(uint32_t(to.height)).u16(uint32_t(to.width)).u16(uint32_t(to.y)).u16(uint32_t(to.x));
			recording.file.add(meta_stretchdib, fields.raw(header).raw(bits));
			return;
		}
		constexpr uint32_t fixed = 80;
		const uint32_t first = (size.header + 3) / 4 * 4;
		fields.rect(box).i32(to.x).i32(to.y).u32(call.u32(5)).u32(call.u32(6)).u32(call.u32(7)).u32(call.u32(8));
		fields.u32(fixed).u32(size.header).u32(fixed + first).u32(size.bits).u32(call.u32(11)).u32(call.u32(12)).i32(to.width).i32(to.height);
		recording.file.add(emr_stretchdibits, fields.raw(header).align(4).raw(bits));
	});
	// SetDIBitsToDevice(dc, x, y, width, height, source x, source y, first row, rows, bits, info, usage).
	wrap("SetDIBitsToDevice", 12, [](Recording &recording) {
		const auto &call = recording.call;
		const Transfer to{call.i32(1), call.i32(2), call.i32(3), call.i32(4)};
		const auto size = dib_size(call, call[10], call.u32(11), call.u32(8));
		const auto header = call.read(call[10], size.header), bits = call.read(call[9], size.bits);
		const auto box = recording.cover(logical_rect(to));
		RecordFields fields;
		if (!recording.file.enhanced) {
			fields.u16(call.u32(11)).u16(call.u32(8)).u16(call.u32(7)).u16(call.u32(6)).u16(call.u32(5));
			fields.u16(uint32_t(to.height)).u16(uint32_t(to.width)).u16(uint32_t(to.y)).u16(uint32_t(to.x));
			recording.file.add(meta_setdibtodev, fields.raw(header).raw(bits));
			return;
		}
		constexpr uint32_t fixed = 76;
		const uint32_t first = (size.header + 3) / 4 * 4;
		fields.rect(box).i32(to.x).i32(to.y).u32(call.u32(5)).u32(call.u32(6)).i32(to.width).i32(to.height);
		fields.u32(fixed).u32(size.header).u32(fixed + first).u32(size.bits).u32(call.u32(11)).u32(call.u32(7)).u32(call.u32(8));
		recording.file.add(emr_setdibitstodevice, fields.raw(header).align(4).raw(bits));
	});
	for (const auto *name : {"SetPixel", "SetPixelV"})
		wrap(name, 4, [](Recording &recording) {
			const auto &call = recording.call;
			recording.cover({call.i32(1), call.i32(2), call.i32(1) + 1, call.i32(2) + 1});
			RecordFields fields;
			if (recording.file.enhanced)
				recording.file.add(emr_setpixelv, fields.u32(call.u32(1)).u32(call.u32(2)).u32(call.u32(3)));
			else
				recording.file.add(0x41f, fields.u32(call.u32(3)).u16(call.u32(2)).u16(call.u32(1)));
		});
	for (const bool extended : {false, true})
		wrap(extended ? "ExtFloodFill" : "FloodFill", extended ? 5 : 4, [extended](Recording &recording) {
			const auto &call = recording.call;
			const uint32_t mode = extended ? call.u32(4) : 0;
			RecordFields fields;
			if (recording.file.enhanced)
				recording.file.add(emr_extfloodfill, fields.u32(call.u32(1)).u32(call.u32(2)).u32(call.u32(3)).u32(mode));
			else
				recording.file.add(0x548, fields.u16(mode).u32(call.u32(3)).u16(call.u32(2)).u16(call.u32(1)));
		});
	// GradientFill(dc, vertices, count, mesh, count, mode).
	wrap("GradientFill", 6, [](Recording &recording) {
		const auto &call = recording.call;
		const auto vertices = call.u32(2), elements = call.u32(4), mode = call.u32(5);
		if (!recording.file.enhanced)
			return;
		if (!vertices || vertices > 262144 || elements > 131072 || mode > 2)
			throw uint32_t(87);
		DesktopRect box{INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN};
		for (uint32_t i = 0; i < vertices; ++i) {
			const auto x = call.load<int32_t>(call[1] + uint64_t(i) * 16), y = call.load<int32_t>(call[1] + uint64_t(i) * 16 + 4);
			box = {std::min(box.left, x), std::min(box.top, y), std::max(box.right, x), std::max(box.bottom, y)};
		}
		RecordFields fields;
		fields.rect(recording.cover(box)).u32(vertices).u32(elements).u32(mode).raw(call.read(call[1], size_t(vertices) * 16));
		recording.file.add(emr_gradientfill, fields.raw(call.read(call[3], size_t(elements) * (mode == 2 ? 12 : 8))));
	});
	// The rectangles of user32 are patterns drawn with a brush of their own.
	for (const bool frame : {false, true})
		wrap(frame ? "FrameRect" : "FillRect", 3, [this, frame](Recording &recording) {
			const auto &call = recording.call;
			const auto brush = call[2] && call[2] <= 31 ? objects.system_brush(int32_t(call[2] - 1)) : call[2];
			const auto select = [&](uint64_t handle) {
				const auto number = record_object(recording.file, objects, handle);
				if (!number)
					throw uint32_t(6);
				RecordFields fields;
				recording.file.enhanced ? recording.file.add(emr_selectobject, fields.u32(*number)) :
					recording.file.add(meta_selectobject, fields.u16(*number));
			};
			const auto rect = read_rectangle(call, call[1]);
			const int32_t width = rect.right - rect.left, height = rect.bottom - rect.top;
			select(brush);
			if (!frame) {
				record_pattern(recording, {rect.left, rect.top, width, height}, rop_patcopy);
			} else {
				for (const auto &edge : {Transfer{rect.left, rect.top, width, 1}, Transfer{rect.left, rect.bottom - 1, width, 1},
						Transfer{rect.left, rect.top, 1, height}, Transfer{rect.right - 1, rect.top, 1, height}})
					record_pattern(recording, edge, rop_patcopy);
			}
			select(recording.dc.brush);
		});
	// DrawIcon(dc, x, y, icon) and DrawIconEx(dc, x, y, icon, width, height, step, brush, flags).
	for (const bool extended : {false, true})
		wrap(extended ? "DrawIconEx" : "DrawIcon", extended ? 9 : 4, [this, extended](Recording &recording) {
			const auto &call = recording.call;
			const auto *icon = objects.icon(call[3]);
			if (!icon || icon->monochrome)
				return;
			const auto &color = icon->image.color;
			const auto pixels = size_t(color.width) * color.height;
			RecordedImage image{int32_t(color.width), int32_t(color.height), {}}, mask = image;
			for (size_t i = 0; i < pixels; ++i) {
				const auto *pixel = &color.rgba[i * 4];
				const uint32_t alpha = pixel[3];
				const auto part = [&](size_t channel) { return uint32_t(pixel[channel]) * alpha / 255; };
				image.pixels.push_back(alpha << 24 | part(0) << 16 | part(1) << 8 | part(2));
				mask.pixels.push_back((255 - alpha) * 0x10101);
			}
			const Transfer to{call.i32(1), call.i32(2), extended && call.i32(4) ? call.i32(4) : image.width, extended && call.i32(5) ? call.i32(5) : image.height};
			if (recording.file.enhanced) {
				// AC_SRC_OVER with the alpha of the image.
				record_image(recording, emr_alphablend, to, image, 0x01ff0000);
				return;
			}
			record_image(recording, 0, to, mask, rop_srcand);
			record_image(recording, 0, to, image, rop_srcpaint);
		});
}

void NativeDesktop::register_metafile_text(ApiRegistry &registry)
{
	struct Text {
		int32_t x, y;
		uint32_t options;
		std::optional<DesktopRect> rect;
		uint64_t address;
		int32_t count;
		uint64_t advances;
		bool ansi;
	};
	const auto measure = [&registry](bool ansi) { return registry.find(ansi ? "GetTextExtentExPointA" : "GetTextExtentExPointW")->second; };
	const auto record = [measure = std::array{measure(false), measure(true)}](Recording &recording, const Text &text) {
		auto &call = recording.call;
		auto &dc = recording.dc;
		if (text.count < 0 || text.count > 65536)
			throw uint32_t(87);
		const auto count = size_t(text.count);
		const size_t unit = text.ansi && !(text.options & 0x10) ? 1 : 2;
		const auto characters = count ? call.read(text.address, count * unit) : std::vector<uint8_t>();
		// Where each character ends and the size of the text, as the font of the context gives them.
		std::vector<int32_t> advances(count);
		int32_t width = 0, height = 0;
		if (count) {
			const auto ends = call.lend(std::vector<uint8_t>(count * 4)), size = call.lend(std::vector<uint8_t>(8));
			auto measuring = call.with({call[0], text.address, uint64_t(count), 0, 0, ends, size});
			measure[text.ansi](measuring);
			height = call.load<int32_t>(size + 4);
			for (size_t i = 0, last = 0; i < count; ++i) {
				const auto end = call.load<int32_t>(ends + i * 4);
				advances[i] = end - int32_t(last);
				last = size_t(end);
			}
		}
		const size_t step = text.options & 0x2000 ? 8 : 4;
		for (size_t i = 0; text.advances && i < count; ++i)
			advances[i] = call.load<int32_t>(text.advances + i * step);
		for (const auto advance : advances)
			width += advance;
		// The box of the text around the point it hangs from.
		const int32_t x = dc.text_align & 1 ? dc.position_x : text.x, y = dc.text_align & 1 ? dc.position_y : text.y;
		const int32_t left = (dc.text_align & 6) == 6 ? x - width / 2 : dc.text_align & 2 ? x - width : x;
		const int32_t top = (dc.text_align & 24) == 24 ? y - height * 4 / 5 : dc.text_align & 8 ? y - height : y;
		DesktopRect box{left, top, left + width, top + height};
		if (text.rect && text.options & 2)
			box = {std::min(box.left, text.rect->left), std::min(box.top, text.rect->top), std::max(box.right, text.rect->right), std::max(box.bottom, text.rect->bottom)};
		const auto pixels = recording.cover(box);
		RecordFields fields;
		if (recording.file.enhanced) {
			constexpr uint32_t fixed = 76;
			const auto after = uint32_t((characters.size() + 3) / 4 * 4);
			const auto &device = recording.file.device;
			const auto scale = [](int32_t millimetres, int32_t pixels) { return 100.0 * millimetres / std::max(pixels, 1); };
			fields.rect(pixels).u32(dc.graphics_mode).f32(scale(device.millimetres_x, device.pixels_x)).f32(scale(device.millimetres_y, device.pixels_y));
			fields.i32(text.x).i32(text.y).u32(uint32_t(count)).u32(fixed).u32(text.options & ~0x2000U).rect(text.rect.value_or(DesktopRect{0, 0, -1, -1}));
			fields.u32(fixed + after).raw(characters).align(4);
			for (const auto advance : advances)
				fields.i32(advance);
			recording.file.add(unit == 1 ? emr_exttextouta : emr_exttextoutw, fields);
			return;
		}
		if (text.options & 0x10)
			return;
		std::vector<uint8_t> narrow;
		for (size_t i = 0; i < characters.size(); i += unit)
			narrow.push_back(unit == 1 || !characters[i + 1] ? characters[i] : uint8_t('?'));
		if (!text.advances && !text.rect) {
			fields.u16(uint32_t(count)).raw(narrow).align(2).u16(uint32_t(text.y)).u16(uint32_t(text.x));
			recording.file.add(meta_textout, fields);
			return;
		}
		fields.u16(uint32_t(text.y)).u16(uint32_t(text.x)).u16(uint32_t(count)).u16(text.options & 6);
		if (text.rect && text.options & 6)
			fields.u16(uint32_t(text.rect->left)).u16(uint32_t(text.rect->top)).u16(uint32_t(text.rect->right)).u16(uint32_t(text.rect->bottom));
		fields.raw(narrow).align(2);
		if (text.advances)
			for (const auto advance : advances)
				fields.u16(uint32_t(advance));
		recording.file.add(meta_exttextout, fields);
	};
	for (const bool ansi : {false, true}) {
		wrap_recorded(registry, objects, ansi ? "TextOutA" : "TextOutW", 5, [record, ansi](Recording &recording) {
			const auto &call = recording.call;
			record(recording, {call.i32(1), call.i32(2), 0, std::nullopt, call[3], call.i32(4), 0, ansi});
		});
		wrap_recorded(registry, objects, ansi ? "ExtTextOutA" : "ExtTextOutW", 8, [record, ansi](Recording &recording) {
			const auto &call = recording.call;
			std::optional<DesktopRect> rect;
			if (call[4])
				rect = read_rectangle(call, call[4]);
			record(recording, {call.i32(1), call.i32(2), call.u32(3), rect, call[5], call.i32(6), call[7], ansi});
		});
	}
}

}
