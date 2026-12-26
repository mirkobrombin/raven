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

// The contours of a glyph as straight lines that stay within a distance of its curves, in units of the font's em.
std::vector<std::vector<Place>> flattened(const Outline &outline, double em, double deviation)
{
	std::vector<std::vector<Place>> contours;
	const auto distance = [](double x, double y) { return std::sqrt(x * x + y * y); };
	for (const auto &contour : outline.contours) {
		std::vector<Place> points;
		Outline::Point last = contour.start;
		const auto add = [&](double x, double y) {
			const Place place{x / em, y / em, 0};
			if (points.empty() || points.back() != place) points.push_back(place);
		};
		add(last.x, last.y);
		const auto curve = [&](Outline::Point first, Outline::Point second, Outline::Point end, bool cubic) {
			// How far a chord strays grows with the second difference of the points and falls with the square of their number.
			double bend = distance(last.x - 2 * first.x + (cubic ? second.x : end.x), last.y - 2 * first.y + (cubic ? second.y : end.y)) / 4;
			if (cubic) bend = 3 * std::max(bend, distance(first.x - 2 * second.x + end.x, first.y - 2 * second.y + end.y) / 4);
			const int steps = std::clamp(int(std::ceil(std::sqrt(bend / deviation))), 1, 64);
			for (int step = 1; step <= steps; ++step) {
				const double t = double(step) / steps, u = 1 - t;
				if (cubic)
					add(u * u * u * last.x + 3 * u * u * t * first.x + 3 * u * t * t * second.x + t * t * t * end.x,
						u * u * u * last.y + 3 * u * u * t * first.y + 3 * u * t * t * second.y + t * t * t * end.y);
				else
					add(u * u * last.x + 2 * u * t * first.x + t * t * end.x, u * u * last.y + 2 * u * t * first.y + t * t * end.y);
			}
			last = end;
		};
		for (const auto &part : contour.parts) {
			const auto &run = part.points;
			if (part.kind == Outline::lines) {
				for (const auto &point : run) { add(point.x, point.y); last = point; }
			} else if (part.kind == Outline::quadratic) {
				for (size_t index = 0; index + 1 < run.size(); ++index) {
					const bool ends = index + 2 == run.size();
					const Outline::Point end = ends ? run[index + 1] : Outline::Point{(run[index].x + run[index + 1].x) / 2, (run[index].y + run[index + 1].y) / 2};
					curve(run[index], {}, end, false);
				}
			} else {
				for (size_t index = 0; index + 2 < run.size(); index += 3) curve(run[index], run[index + 1], run[index + 2], true);
			}
		}
		while (points.size() > 1 && points.back() == points.front()) points.pop_back();
		if (points.size() > 1) contours.push_back(std::move(points));
	}
	return contours;
}

// One face of a filled glyph, seen from in front or from behind.
void draw_face(const std::vector<std::vector<Place>> &contours, double depth, bool behind)
{
	struct Points { std::deque<Place> made; } points;
	auto *tessellator = gluNewTess();
	if (!tessellator) throw std::bad_alloc();
	const auto set = [tessellator](GLenum which, auto function) { gluTessCallback(tessellator, which, reinterpret_cast<_GLUfuncptr>(function)); };
	set(GLU_TESS_BEGIN, glBegin);
	set(GLU_TESS_END, glEnd);
	set(GLU_TESS_VERTEX, glVertex3dv);
	set(GLU_TESS_COMBINE_DATA, +[](GLdouble place[3], void *[4], GLfloat[4], void **made, void *data) {
		auto &all = static_cast<Points *>(data)->made;
		all.push_back({place[0], place[1], place[2]});
		*made = all.back().data();
	});
	gluTessProperty(tessellator, GLU_TESS_WINDING_RULE, GLU_TESS_WINDING_NONZERO);
	const GLdouble normal = behind ? -1 : 1;
	gluTessNormal(tessellator, 0, 0, normal);
	glNormal3d(0, 0, normal);
	gluTessBeginPolygon(tessellator, &points);
	for (const auto &contour : contours) {
		gluTessBeginContour(tessellator);
		for (const auto &place : contour) {
			points.made.push_back({place[0], place[1], depth});
			gluTessVertex(tessellator, points.made.back().data(), points.made.back().data());
		}
		gluTessEndContour(tessellator);
	}
	gluTessEndPolygon(tessellator);
	gluDeleteTess(tessellator);
}

// The sides between the two faces, each looking away from the glyph.
void draw_sides(const std::vector<std::vector<Place>> &contours, double depth)
{
	double area = 0;
	for (const auto &contour : contours)
		for (size_t index = 0; index < contour.size(); ++index) {
			const auto &from = contour[index], &to = contour[(index + 1) % contour.size()];
			area += from[0] * to[1] - to[0] * from[1];
		}
	// The outer contours of most fonts run clockwise, which leaves the outside on their left.
	const bool clockwise = area < 0;
	glBegin(GL_QUADS);
	for (const auto &contour : contours)
		for (size_t index = 0; index < contour.size(); ++index) {
			const auto *from = &contour[index], *to = &contour[(index + 1) % contour.size()];
			if (!clockwise) std::swap(from, to);
			const double x = (*to)[0] - (*from)[0], y = (*to)[1] - (*from)[1], length = std::sqrt(x * x + y * y);
			if (length > 0) glNormal3d(-y / length, x / length, 0);
			glVertex3d((*from)[0], (*from)[1], 0);
			glVertex3d((*to)[0], (*to)[1], 0);
			glVertex3d((*to)[0], (*to)[1], depth);
			glVertex3d((*from)[0], (*from)[1], depth);
		}
	glEnd();
}

void draw_lines(const std::vector<std::vector<Place>> &contours, double depth)
{
	const auto loops = [&contours](double at) {
		for (const auto &contour : contours) {
			glBegin(GL_LINE_LOOP);
			for (const auto &place : contour) glVertex3d(place[0], place[1], at);
			glEnd();
		}
	};
	loops(0);
	if (depth == 0) return;
	loops(depth);
	glBegin(GL_LINES);
	for (const auto &contour : contours)
		for (const auto &place : contour) {
			glVertex3d(place[0], place[1], 0);
			glVertex3d(place[0], place[1], depth);
		}
	glEnd();
}

// wglUseFontOutlines(context, first, count, first list, deviation, extrusion, lines or polygons, metrics of each glyph)
void use_outlines(ApiCall &call, DesktopObjects &objects, bool narrow)
{
	const auto floating = float_arguments(call);
	const auto deviation = scalar_argument<GLfloat>(call, floating, 4), extrusion = scalar_argument<GLfloat>(call, floating, 5);
	const auto *dc = objects.dc(call[0]);
	const auto *font = dc ? objects.font(dc->font) : nullptr;
	if (!font) { call.fail(6); return; }
	if (call.u32(2) > most_glyphs || call.u32(6) > 1 || !(deviation >= 0) || !(extrusion >= 0)) { call.fail(87); return; }
	const bool filled = call.u32(6) == 1;
	auto definition = font->definition;
	const auto em = objects.text().logical_units_per_em(definition);
	if (!em) { call.fail(87); return; }
	// The font in its design size: a height of one em, whose width follows unless the program gave one.
	int32_t height, width;
	std::memcpy(&height, definition.data(), 4);
	std::memcpy(&width, definition.data() + 4, 4);
	const int32_t design = -int32_t(em);
	width = height ? int32_t(int64_t(width) * em / std::abs(int64_t(height))) : 0;
	std::memcpy(definition.data(), &design, 4);
	std::memcpy(definition.data() + 4, &width, 4);
	const double depth = -double(extrusion), tolerance = std::max(double(deviation) * em, 1.0);
	uint32_t list = call.u32(3);
	uint64_t metrics = call[7];
	constexpr std::array<float, 4> as_it_is{1, 0, 0, 1};
	for (const auto character : characters(call.u32(1), call.u32(2), narrow)) {
		const auto outline = objects.text().glyph_outline(definition, character, false, as_it_is, false, false);
		if (!outline) { call.fail(120); return; }
		const auto contours = flattened(*outline, em, tolerance);
		const float along = float(outline->box.advance) / float(em), up = outline->advance.y / float(em);
		if (metrics) {
			const auto &box = outline->box;
			const float scale = 1 / float(em);
			const std::array<float, 6> values{float(box.right - box.left) * scale, float(box.bottom - box.top) * scale, float(box.left) * scale,
				float(-box.top) * scale, along, up};
			call.store(metrics, values);
			metrics += sizeof(values);
		}
		glNewList(list++, GL_COMPILE);
		if (!contours.empty() && filled) {
			glFrontFace(GL_CCW);
			draw_face(contours, 0, false);
			if (depth != 0) {
				draw_face(contours, depth, true);
				draw_sides(contours, depth);
			}
		} else if (!contours.empty()) {
			draw_lines(contours, depth);
		}
		glTranslatef(along, up, 0);
		glEndList();
	}
	call.ret(1);
}

}

void register_wgl_fonts(const CallPlacer &place, DesktopObjects &objects, CallFinder find)
{
	for (const bool narrow : {true, false}) {
		place(Signature{narrow ? "wglUseFontBitmapsA" : "wglUseFontBitmapsW", 4}, true, [find, narrow](ApiCall &call) {
			const auto glyph_outline = find ? find("GetGlyphOutlineW") : std::nullopt;
			if (!glyph_outline) { call.fail(120); return; }
			use_bitmaps(call, glyph_outline->second, narrow);
		});
		place(Signature{narrow ? "wglUseFontOutlinesA" : "wglUseFontOutlinesW", 8}, true,
			[&objects, narrow](ApiCall &call) { use_outlines(call, objects, narrow); });
	}
}

}
