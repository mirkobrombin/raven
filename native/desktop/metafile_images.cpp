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
