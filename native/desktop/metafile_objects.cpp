#include "gdi.h"
#include "metafile_record.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

// What a metafile holds of the objects drawn with: pens, brushes, fonts and images.

namespace raven {

namespace {

// ENHMETA_STOCK_OBJECT with the number GetStockObject takes.
std::optional<uint32_t> stock_number(uint64_t handle)
{
	constexpr uint32_t stock = 0x80000000;
	if (handle >= desktop_stock_brush && handle < desktop_stock_brush + 6)
		return stock | uint32_t(handle - desktop_stock_brush);
	if (handle == desktop_stock_brush + 6)
		return stock | 18;
	if (handle >= desktop_stock_pen && handle < desktop_stock_pen + 3)
		return stock | uint32_t(handle - desktop_stock_pen + 6);
	if (handle == desktop_stock_pen + 3)
		return stock | 19;
	if (handle == desktop_fixed_font)
		return stock | 16;
	if (handle == desktop_system_font)
		return stock | 13;
	if (handle == desktop_gui_font)
		return stock | 17;
	return std::nullopt;
}

RecordedImage pattern_image(const DesktopBrush &brush)
{
	RecordedImage image{int32_t(brush.pattern_width), int32_t(brush.pattern_height), {}};
	for (const auto color : brush.pattern)
		image.pixels.push_back(brush.pattern_mono ? (color ? 0xffffffU : 0U) : color_red(color) << 16 | color_green(color) << 8 | color_blue(color));
	return image;
}

// A monochrome pattern, drawn in the text and the background color of its context, as a bitmap of one bit a pixel.
void record_mono_brush(MetafileRecorder &file, const DesktopBrush &brush, uint32_t number)
{
	const size_t stride = (size_t(brush.pattern_width) + 31) / 32 * 4;
	std::vector<uint8_t> bits(stride * brush.pattern_height);
	for (size_t row = 0; row < brush.pattern_height; ++row)
		for (size_t column = 0; column < brush.pattern_width; ++column)
			if (brush.pattern[row * brush.pattern_width + column])
				bits[(brush.pattern_height - 1 - row) * stride + column / 8] |= uint8_t(0x80 >> column % 8);
	RecordFields header;
	header.u32(40).u32(brush.pattern_width).u32(brush.pattern_height).u16(1).u16(1).u32(0).u32(uint32_t(bits.size())).u32(0).u32(0).u32(2).u32(0);
	header.u32(0).u32(0xffffff);
	RecordFields fields;
	file.add(emr_createmonobrush, fields.u32(number).u32(0).u32(32).u32(uint32_t(header.size())).u32(uint32_t(32 + header.size()))
		.u32(uint32_t(bits.size())).raw(header.data()).raw(bits));
}

void record_brush(MetafileRecorder &file, const DesktopBrush &brush, uint32_t number)
{
	RecordFields fields;
	if (brush.pattern_mono && file.enhanced) {
		record_mono_brush(file, brush, number);
		return;
	}
	if (!brush.pattern.empty()) {
		const auto image = pattern_image(brush);
		const auto header = image.header(), bits = image.bits();
		if (file.enhanced)
			file.add(emr_createdibpatternbrushpt, fields.u32(number).u32(0).u32(32).u32(uint32_t(header.size())).u32(uint32_t(32 + header.size()))
				.u32(uint32_t(bits.size())).raw(header).raw(bits));
		else
			file.add(meta_dibpatternbrush, fields.u16(5).u16(0).raw(header).raw(bits));
		return;
	}
	const uint32_t style = brush.hollow ? 1 : brush.style;
	if (file.enhanced)
		file.add(emr_createbrushindirect, fields.u32(number).u32(style).u32(brush.color).u32(brush.hatch));
	else
		file.add(meta_createbrush, fields.u16(style).u32(brush.color).u16(brush.hatch));
}

void record_pen(MetafileRecorder &file, const DesktopPen &pen, uint32_t number)
{
	RecordFields fields;
	const uint32_t style = pen.hollow ? 5 : pen.style;
	if (!file.enhanced)
		file.add(meta_createpen, fields.u16(style).u16(uint32_t(pen.width)).u16(0).u32(pen.color));
	else if (pen.geometric)
		// EXTLOGPEN of a solid geometric pen, whose place for a first dash stays.
		file.add(emr_extcreatepen, fields.u32(number).u32(0).u32(0).u32(0).u32(0).u32(style | 0x10000).i32(pen.width).u32(0).u32(pen.color).u32(0)
			.u32(0).u32(0));
	else
		file.add(emr_createpen, fields.u32(number).u32(style).i32(pen.width).i32(0).u32(pen.color));
}

void record_font(MetafileRecorder &file, const DesktopFont &font, uint32_t number)
{
	RecordFields fields;
	if (file.enhanced) {
		// EXTLOGFONTW: the LOGFONTW, with the full name, the style and the rest left empty.
		file.add(emr_extcreatefontindirectw, fields.u32(number).raw(font.definition).align(332 - 8));
		return;
	}
	// The LOGFONT of 16-bit Windows: five numbers of 16 bits, the eight flags and the face as narrow characters.
	int32_t numbers[5];
	std::memcpy(numbers, font.definition.data(), sizeof numbers);
	for (const auto number_ : numbers)
		fields.u16(uint32_t(number_));
	fields.raw(std::span(font.definition).subspan(20, 8));
	std::vector<uint8_t> face(32);
	for (size_t i = 0; i < 31; ++i)
		face[i] = font.definition[28 + i * 2];
	file.add(meta_createfont, fields.raw(face));
}

}

std::optional<uint32_t> record_object(MetafileRecorder &file, DesktopObjects &objects, uint64_t handle)
{
	if (file.enhanced)
		if (const auto stock = stock_number(handle))
			return stock;
	if (const auto known = file.index(handle))
		return known;
	const auto *brush = objects.brush(handle);
	const auto *pen = objects.pen(handle);
	const auto *font = objects.font(handle);
	if (!brush && !pen && !font)
		return std::nullopt;
	const auto number = file.hold(handle);
	if (brush)
		record_brush(file, *brush, number);
	else if (pen)
		record_pen(file, *pen, number);
	else
		record_font(file, *font, number);
	return number;
}

std::vector<uint8_t> RecordedImage::header() const
{
	RecordFields fields;
	fields.u32(40).i32(width).i32(height).u16(1).u16(32).u32(0).u32(uint32_t(pixels.size() * 4)).u32(0).u32(0).u32(0).u32(0);
	return fields.data();
}

std::vector<uint8_t> RecordedImage::bits() const
{
	std::vector<uint8_t> bytes(pixels.size() * 4);
	const auto stride = size_t(width) * 4;
	for (size_t row = 0; row < size_t(height); ++row)
		std::memcpy(bytes.data() + (size_t(height) - 1 - row) * stride, pixels.data() + row * size_t(width), stride);
	return bytes;
}

RecordedImage read_image(DesktopObjects &objects, DesktopDC &source, const DesktopDC &destination, int32_t x, int32_t y, int32_t width, int32_t height)
{
	const DeviceMap map(source);
	const auto first = map.point(x, y), last = map.point(double(x) + width, double(y) + height);
	RecordedImage image{int32_t(std::abs(int64_t(last[0]) - first[0])), int32_t(std::abs(int64_t(last[1]) - first[1])), {}};
	if (int64_t(image.width) * image.height > 1 << 26)
		throw uint32_t(8);
	const Painter painter(objects, source);
	const bool mono = painter.bitmap.depth == 1;
	image.pixels.reserve(size_t(image.width) * size_t(image.height));
	for (int32_t row = 0; row < image.height; ++row)
		for (int32_t column = 0; column < image.width; ++column) {
			// An image that runs backwards is kept mirrored, with its extents as they are drawn.
			const int64_t at_x = int64_t(first[0]) + (last[0] < first[0] ? -1 - column : column) + source.origin_x;
			const int64_t at_y = int64_t(first[1]) + (last[1] < first[1] ? -1 - row : row) + source.origin_y;
			uint32_t color = painter.read(at_x, at_y), alpha = 0;
			if (mono)
				color = color ? destination.background_color : destination.text_color;
			else if (painter.bitmap.depth == 32 && at_x >= 0 && at_y >= 0 && at_x < painter.bitmap.width && at_y < painter.bitmap.height)
				alpha = painter.pixel_pointer(at_x, at_y)[3];
			image.pixels.push_back(alpha << 24 | color_red(color) << 16 | color_green(color) << 8 | color_blue(color));
		}
	return image;
}

}
