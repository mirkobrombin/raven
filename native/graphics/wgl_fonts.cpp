// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

#include "wgl_fonts.h"
#include "text.h"
#include "desktop/objects.h"
#include "nt/text.h"

#include <GL/gl.h>
#include <GL/glu.h>
#include <algorithm>
#include <cmath>
#include <deque>

namespace raven {

namespace {

using Outline = TextRenderer::GlyphOutline;
using Place = std::array<GLdouble, 3>;

constexpr uint32_t most_glyphs = 65536;

// The characters of a call: count of them from first on, which the narrow forms take as bytes of the program's code page.
std::vector<uint16_t> characters(uint32_t first, uint32_t count, bool narrow)
{
	std::vector<uint16_t> result;
	for (uint32_t index = 0; index < count; ++index) {
		uint16_t character = uint16_t(first + index);
		if (narrow) {
			const auto wide = from_ansi(std::string(1, char(first + index)), system_ansi_page());
			character = wide.empty() ? 0 : uint16_t(wide[0]);
		}
		result.push_back(character);
	}
	return result;
}

// The current context's way of reading pixels, set to that of glyph bitmaps while the lists are made.
class BitmapStore {
public:
	BitmapStore()
	{
		glPushClientAttrib(GL_CLIENT_PIXEL_STORE_BIT);
		for (const GLenum name : {GL_UNPACK_SWAP_BYTES, GL_UNPACK_LSB_FIRST, GL_UNPACK_ROW_LENGTH, GL_UNPACK_SKIP_ROWS, GL_UNPACK_SKIP_PIXELS})
			glPixelStorei(name, 0);
		glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
	}
	~BitmapStore() { glPopClientAttrib(); }
	BitmapStore(const BitmapStore &) = delete;
};

// wglUseFontBitmaps(context, first, count, first list)
void use_bitmaps(ApiCall &call, const ApiHandler &glyph_outline, bool narrow)
{
	if (call.u32(2) > most_glyphs) { call.fail(87); return; }
	constexpr uint64_t bitmap_form = 1, failed = 0xffffffffU;
	// The glyph as it is, in fixed point.
	const auto matrix = call.lend({0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0});
	const auto metrics = call.lend(std::vector<uint8_t>(20));
	const BitmapStore store;
	uint32_t list = call.u32(3);
	for (const auto character : characters(call.u32(1), call.u32(2), narrow)) {
		auto measured = call.with({call[0], character, bitmap_form, metrics, 0, 0, matrix});
		glyph_outline(measured);
		if (uint32_t(measured.result) == failed) { call.ret(0); return; }
		const size_t size = uint32_t(measured.result);
		std::vector<uint8_t> rows(size);
		if (size) {
			const auto room = call.lend(std::vector<uint8_t>(size));
			auto drawn = call.with({call[0], character, bitmap_form, metrics, size, room, matrix});
			glyph_outline(drawn);
			if (uint32_t(drawn.result) == failed) { call.ret(0); return; }
			rows = call.read(room, size);
		}
		const auto width = call.load<uint32_t>(metrics), height = call.load<uint32_t>(metrics + 4);
		const auto left = call.load<int32_t>(metrics + 8), top = call.load<int32_t>(metrics + 12);
		const auto along = call.load<int16_t>(metrics + 16), down = call.load<int16_t>(metrics + 18);
		// OpenGL keeps the lowest row first.
		std::vector<uint8_t> turned(size);
		const size_t stride = size && height ? size / height : 0;
		for (size_t row = 0; stride && row < height; ++row)
			std::copy_n(rows.begin() + ptrdiff_t(row * stride), stride, turned.begin() + ptrdiff_t((height - 1 - row) * stride));
		glNewList(list++, GL_COMPILE);
		if (size) glBitmap(GLsizei(width), GLsizei(height), GLfloat(-left), GLfloat(int32_t(height) - top), along, down, turned.data());
		else glBitmap(0, 0, 0, 0, along, down, nullptr);
		glEndList();
	}
	call.ret(1);
}
