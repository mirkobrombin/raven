#pragma once

#include "objects.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <emmintrin.h>
#include <functional>
#include <span>
#include <vector>

namespace raven {

constexpr uint32_t rop_srccopy = 0x00cc0020, rop_patcopy = 0x00f00021;

// COLORREF 0x00bbggrr.
inline uint32_t color_red(uint32_t color) { return color & 0xff; }
inline uint32_t color_green(uint32_t color) { return (color >> 8) & 0xff; }
inline uint32_t color_blue(uint32_t color) { return (color >> 16) & 0xff; }

// Combines two 8-bit channels with a ternary raster operation (pattern, source, destination).
uint8_t combine_ternary(uint32_t operation, uint8_t pattern, uint8_t source, uint8_t destination);

// Drawing on one device context. Coordinates are logical; the painter adds the DC origin and honors every clip.
class Painter {
public:
	// Throws a Windows error code when the DC has no drawable 32-bit surface.
	Painter(DesktopObjects &objects, DesktopDC &dc);
	DesktopObjects &objects;
	DesktopDC &dc;
	DesktopBitmap &bitmap;

	bool visible(int64_t device_x, int64_t device_y) const;
	// A device-space pixel with raster operation applied; returns false when it was clipped away.
	bool plot(int64_t device_x, int64_t device_y, uint32_t color, uint32_t rop2 = 13);
	uint32_t read(int64_t device_x, int64_t device_y) const;
	// Fills logical pixels [left,right) x [top,bottom) with a brush, aligned to the brush origin.
	void fill(int64_t left, int64_t top, int64_t right, int64_t bottom, const DesktopBrush &brush);
	// The same as plot() of the color on each device pixel of [left,right) x [top,bottom).
	void cover(int64_t left, int64_t top, int64_t right, int64_t bottom, uint32_t color);
	// Draws a pen stroke between logical points, optionally including the last point.
	struct Stroke { int64_t distance = 0; };
	void line(int64_t x0, int64_t y0, int64_t x1, int64_t y1, const DesktopPen &pen, bool include_end, Stroke &stroke);
	void polyline(std::span<const std::pair<int32_t, int32_t>> points, const DesktopPen &pen, bool closed);
	void ellipse(int64_t left, int64_t top, int64_t right, int64_t bottom, int64_t round_width, int64_t round_height, bool rounded);
	void polygon(std::span<const std::pair<int32_t, int32_t>> points);
	bool changed() const { return dirty; }
	// Raw BGRA bytes of a 32-bit surface pixel (no clip test); mark() records what the caller modified.
	uint8_t *pixel_pointer(int64_t device_x, int64_t device_y) const;
	void mark(int64_t left, int64_t top, int64_t right, int64_t bottom)
	{
		dirty = true;
		dc.touch(left, top, right, bottom);
	}
	// Lays a color over an area of a 32-bit surface, all of which may be painted, as strongly as the coverage of each row says.
	template<typename Coverage>
	void tint(const DesktopRect &area, uint32_t color, const Coverage &coverage)
	{
		const uint32_t ink[3] = {color >> 16 & 255, color >> 8 & 255, color & 255};
		const uint8_t solid[4] = {uint8_t(ink[0]), uint8_t(ink[1]), uint8_t(ink[2]), 0};
		for (int64_t y = area.top; y < area.bottom; ++y) {
			const uint8_t *alphas = coverage(y);
			uint8_t *pixel = pixel_pointer(area.left, y);
			int64_t left = int64_t(area.right) - area.left;
			for (; left >= 4; left -= 4, pixel += 16, alphas += 4)
				tint_four(pixel, alphas, solid);
			for (; left > 0; --left, pixel += 4) {
				const uint32_t alpha = *alphas++;
				if (!alpha)
					continue;
				if (alpha >= 250) {
					std::memcpy(pixel, solid, 4);
					continue;
				}
				for (size_t channel = 0; channel < 3; ++channel)
					pixel[channel] = uint8_t((ink[channel] * alpha + pixel[channel] * (255 - alpha) + 127) / 255);
				pixel[3] = 0;
			}
		}
		mark(area.left, area.top, area.right, area.bottom);
	}

private:
	// What tint does to a pixel, for four of them at once.
	static void tint_four(uint8_t *pixels, const uint8_t *alphas, const uint8_t (&solid)[4])
	{
		uint32_t four, ink;
		std::memcpy(&four, alphas, 4);
		if (!four)
			return;
		std::memcpy(&ink, solid, 4);
		const __m128i zero = _mm_setzero_si128(), full = _mm_set1_epi16(255), half = _mm_set1_epi16(127), inverse = _mm_set1_epi16(int16_t(0x8081));
		__m128i alpha = _mm_cvtsi32_si128(int32_t(four));
		alpha = _mm_unpacklo_epi8(alpha, alpha);
		alpha = _mm_unpacklo_epi16(alpha, alpha);
		const __m128i none = _mm_cmpeq_epi8(alpha, zero);
		alpha = _mm_or_si128(alpha, _mm_cmpeq_epi8(_mm_max_epu8(alpha, _mm_set1_epi8(int8_t(250))), alpha));
		const __m128i below = _mm_loadu_si128(reinterpret_cast<const __m128i *>(pixels)), color = _mm_unpacklo_epi8(_mm_set1_epi32(int32_t(ink)), zero);
		// Division by 255 of a number of 16 bits, as the product with 0x8081 shifted right by 23.
		const auto mixed = [&](__m128i strength, __m128i under) {
			const __m128i sum = _mm_add_epi16(_mm_mullo_epi16(color, strength), _mm_mullo_epi16(under, _mm_sub_epi16(full, strength)));
			return _mm_srli_epi16(_mm_mulhi_epu16(_mm_add_epi16(sum, half), inverse), 7);
		};
		const __m128i low = mixed(_mm_unpacklo_epi8(alpha, zero), _mm_unpacklo_epi8(below, zero));
		const __m128i high = mixed(_mm_unpackhi_epi8(alpha, zero), _mm_unpackhi_epi8(below, zero));
		const __m128i result = _mm_and_si128(_mm_packus_epi16(low, high), _mm_set1_epi32(0xffffff));
		_mm_storeu_si128(reinterpret_cast<__m128i *>(pixels), _mm_or_si128(_mm_and_si128(none, below), _mm_andnot_si128(none, result)));
	}
	uint8_t *row_pointer(int64_t device_y) const;
	void stamp(int64_t x, int64_t y, const DesktopPen &pen);
	bool thin_line(int64_t x0, int64_t y0, int64_t x1, int64_t y1, uint32_t color, bool include_end);
	bool dirty = false;
};

// The color of a pixel of 16 bits, whose channels are widened by repeating their highest bits. Green has five bits, or six where the bitmap
// says so with the mask below.
inline constexpr uint32_t green_of_six = 0x7e0;
inline uint32_t color_of_word(uint32_t word, bool six)
{
	const auto wide = [](uint32_t five) { return five << 3 | five >> 2; };
	const uint32_t green = six ? (word >> 5 & 63) << 2 | (word >> 9 & 3) : wide(word >> 5 & 31);
	return wide(word >> (six ? 11 : 10) & 31) | green << 8 | wide(word & 31) << 16;
}

// The color a brush paints at a pattern position (second value false when the pixel is left alone).
std::pair<uint32_t, bool> brush_color_at(const DesktopBrush &brush, const DesktopDC &dc, int64_t pattern_x, int64_t pattern_y);

// What GetDeviceCaps answers for a device context; throws a Windows error code when it has no bitmap.
uint32_t device_caps(const DesktopObjects &objects, const DesktopDC &dc, int32_t index);
uint32_t printer_caps(const PrinterDevice &device, int32_t index);

// Raster-operation transfer between device contexts (source may be null for pattern operations); true when pixels changed.
// Bytes per row, and the COLORREF of one pixel of a row, for a bitmap of any depth.
size_t bitmap_row_bytes(const DesktopBitmap &bitmap);
uint32_t bitmap_color(const DesktopBitmap &bitmap, const uint8_t *row, int64_t x);
bool blit(DesktopObjects &objects, DesktopDC &destination, int32_t dx, int32_t dy, int32_t dw, int32_t dh, DesktopDC *source_dc,
	int32_t sx, int32_t sy, int32_t sw, int32_t sh, uint32_t rop);

// Resolves the brush and pen a DC has selected, including the stock DC brush and DC pen colors.
const DesktopBrush &selected_brush(DesktopObjects &objects, const DesktopDC &dc);
const DesktopPen &selected_pen(DesktopObjects &objects, const DesktopDC &dc);

// Logical points joined by straight lines, as a path records them; one that is closed ends with its first point again.
using Figure = std::vector<std::array<double, 2>>;
// The pixels closed polygons cover, row by row at pixel centres: ALTERNATE (even_odd) or WINDING filling over the edges of all of
// them together, each polygon closed back to its first point.
DesktopRegion polygon_region(const std::vector<Figure> &polygons, bool even_odd);

// The lines a chain of cubic Bezier curves is drawn as: its first point, then three points for each curve.
Figure flatten_curves(const Figure &points);
// Adds a figure to the path of a context whose path bracket is open, instead of drawing it; false when none is. One that starts where the
// last open figure of the path ends continues it, and a closed one gets its first point again at its end.
bool record_figure(DesktopDC &dc, Figure figure, bool closed);

// The lines an arc of an ellipse is drawn as, from an angle over a sweep in radians, both counterclockwise as seen on the screen.
Figure arc_figure(double center_x, double center_y, double radius_x, double radius_y, double start, double sweep);

// The part of the ellipse between the edges given that lies between the rays from its centre through two points; empty without an ellipse.
Figure elliptical_figure(double left, double top, double right, double bottom, std::array<double, 2> from, std::array<double, 2> to, bool clockwise);

// The outline of a rectangle whose corners are quarters of an ellipse of the given size; as wide and high as the rectangle, an ellipse.
Figure rounded_figure(int32_t left, int32_t top, int32_t right, int32_t bottom, int32_t round_width, int32_t round_height);

}
