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
