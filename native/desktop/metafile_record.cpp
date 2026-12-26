#include "api.h"
#include "gdi.h"
#include "metafile_record.h"

#include <algorithm>
#include <cmath>

// What is drawn on a metafile context becomes records, those of an enhanced metafile or those of 16-bit Windows, and is then answered as
// on any context, so that its state, its position and its path stay right. This part records the state, the objects and the figures.

namespace raven {

DesktopRect Recording::cover(const DesktopRect &logical, int32_t around) const
{
	auto box = DeviceMap(dc).box(logical);
	if (!dc.mapped) {
		box.left += dc.user_dx;
		box.right += dc.user_dx;
		box.top += dc.user_dy;
		box.bottom += dc.user_dy;
	}
	box = {box.left - around, box.top - around, std::max(box.right, box.left + 1) + around, std::max(box.bottom, box.top + 1) + around};
	if (dc.application_clip) {
		const auto clip = dc.application_clip->bounds();
		box = {std::max(box.left, clip.left), std::max(box.top, clip.top), std::min(box.right, clip.right), std::min(box.bottom, clip.bottom)};
	}
	file.cover(box);
	return {box.left, box.top, box.right - 1, box.bottom - 1};
}

DesktopRect Recording::cover_stroke(const DesktopObjects &objects, const DesktopRect &logical) const
{
	const auto *pen = objects.pen(dc.pen);
	return cover(logical, pen && !pen->hollow && pen->width > 1 ? DeviceMap(dc).width(pen->width) / 2 + 1 : 0);
}

void wrap_recorded(ApiRegistry &registry, DesktopObjects &objects, std::string_view name, uint32_t arguments, RecordBody body)
{
	const auto known = registry.find(name);
	registry.wrap(name, known ? known->first : arguments, [&objects, body = std::move(body)](ApiCall &call, const ApiHandler &previous) {
		if (auto *dc = objects.dc(call[0]); dc && dc->recorder) {
			Recording recording{call, *dc, *dc->recorder};
			try {
				body(recording);
			} catch (const uint32_t &error) {
				call.fail(error);
				return;
			}
		}
		previous(call);
	});
}

namespace {

// Calls whose record holds their arguments as they are: how each is written in a record of 16-bit Windows, where the last argument comes
// first, a letter for each argument: 'w' for 16 bits and 'd' for 32.
struct PlainCall {
	const char *name;
	uint32_t enhanced, windows;
	const char *arguments;
};

constexpr uint32_t none = UINT32_MAX;

constexpr PlainCall plain_calls[] = {
	{"SetBkMode", emr_setbkmode, 0x102, "w"}, {"SetMapMode", emr_setmapmode, 0x103, "w"}, {"SetROP2", emr_setrop2, 0x104, "w"},
	{"SetPolyFillMode", emr_setpolyfillmode, 0x106, "w"}, {"SetStretchBltMode", emr_setstretchbltmode, 0x107, "w"},
	{"SetTextAlign", emr_settextalign, 0x12e, "w"}, {"SetTextColor", emr_settextcolor, 0x209, "d"}, {"SetBkColor", emr_setbkcolor, 0x201, "d"},
	{"SetWindowOrgEx", emr_setwindoworgex, 0x20b, "ww"}, {"SetWindowExtEx", emr_setwindowextex, 0x20c, "ww"},
	{"SetViewportOrgEx", emr_setviewportorgex, 0x20d, "ww"}, {"SetViewportExtEx", emr_setviewportextex, 0x20e, "ww"},
	{"ScaleWindowExtEx", emr_scalewindowextex, 0x410, "wwww"}, {"ScaleViewportExtEx", emr_scaleviewportextex, 0x412, "wwww"},
	{"SetBrushOrgEx", emr_setbrushorgex, none, "ww"}, {"OffsetClipRgn", emr_offsetcliprgn, 0x220, "ww"},
	{"ExcludeClipRect", emr_excludecliprect, 0x415, "wwww"}, {"IntersectClipRect", emr_intersectcliprect, 0x416, "wwww"},
	{"MoveToEx", emr_movetoex, 0x214, "ww"}, {"SaveDC", emr_savedc, 0x1e, ""}, {"SetArcDirection", emr_setarcdirection, none, "w"},
	{"SetMiterLimit", emr_setmiterlimit, none, "d"}, {"SetLayout", emr_setlayout, 0x149, "d"}, {"SetMapperFlags", emr_setmapperflags, 0x231, "d"},
	{"SetTextCharacterExtra", none, 0x108, "w"}, {"SetTextJustification", none, 0x20a, "ww"},
	{"BeginPath", emr_beginpath, none, ""}, {"EndPath", emr_endpath, none, ""}, {"CloseFigure", emr_closefigure, none, ""},
	{"FlattenPath", emr_flattenpath, none, ""}, {"WidenPath", emr_widenpath, none, ""}, {"AbortPath", emr_abortpath, none, ""},
	{"SelectClipPath", emr_selectclippath, none, "d"}, {"SetMetaRgn", emr_setmetargn, none, ""},
};

void record_plain(const Recording &recording, uint32_t type, const char *arguments)
{
	RecordFields fields;
	const auto count = std::strlen(arguments);
	for (size_t i = 0; i < count; ++i) {
		const size_t at = recording.file.enhanced ? i : count - 1 - i;
		if (recording.file.enhanced || arguments[at] == 'd')
			fields.u32(recording.call.u32(at + 1));
		else
			fields.u16(recording.call.u32(at + 1));
	}
	recording.file.add(type, fields);
}

// The points of a call and the logical rectangle they span.
struct Points {
	std::vector<int32_t> values;
	DesktopRect box{INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN};
	bool small = true;

	Points(const ApiCall &call, uint64_t address, uint64_t count)
	{
		if (count > 1048576)
			throw uint32_t(87);
		values.resize(count * 2);
		const auto bytes = call.read(address, values.size() * 4);
		std::memcpy(values.data(), bytes.data(), bytes.size());
		for (size_t i = 0; i < values.size(); i += 2)
			include(values[i], values[i + 1]);
	}
	void include(int32_t x, int32_t y)
	{
		box = {std::min(box.left, x), std::min(box.top, y), std::max(box.right, x), std::max(box.bottom, y)};
		small = small && x == int16_t(x) && y == int16_t(y);
	}
	void write(RecordFields &fields, bool narrow) const
	{
		for (const auto value : values)
			narrow ? fields.u16(uint32_t(value)) : fields.i32(value);
	}
};

// The records of points as 16-bit numbers come as many after the ones of 32 bits in every call.
constexpr uint32_t narrow_points = 83;

RecordFields region_data(const DesktopRegion &region)
{
	const auto rectangles = region.rectangles();
	RecordFields fields;
	fields.u32(32).u32(1).u32(uint32_t(rectangles.size())).u32(uint32_t(rectangles.size() * 16));
	fields.rect(region.empty() ? DesktopRect{} : region.bounds());
	for (const auto &rectangle : rectangles)
		fields.rect(rectangle);
	return fields;
}

uint32_t require_object(const Recording &recording, DesktopObjects &objects, uint64_t handle)
{
	const auto number = record_object(recording.file, objects, handle);
	if (!number)
		throw uint32_t(6);
	return *number;
}

}

void NativeDesktop::register_metafile_records(ApiRegistry &registry)
{
	register_metafile_images(registry);
	register_metafile_text(registry);
	const auto wrap = [this, &registry](std::string_view name, uint32_t arguments, RecordBody body) {
		wrap_recorded(registry, objects, name, arguments, std::move(body));
	};
	// ---- state ----
	for (const auto &plain : plain_calls)
		wrap(plain.name, uint32_t(std::strlen(plain.arguments)) + 1, [plain](Recording &recording) {
			if (const auto type = recording.file.enhanced ? plain.enhanced : plain.windows; type != none)
				record_plain(recording, type, plain.arguments);
		});
	// A level counted from the first one saved is written as one counted back from the last.
	wrap("RestoreDC", 2, [](Recording &recording) {
		const auto saved = int32_t(recording.dc.saved.size());
		int32_t level = recording.call.i32(1);
		if (level > 0)
			level -= saved + 1;
		if (level >= 0 || level < -saved)
			throw uint32_t(87);
		RecordFields fields;
		recording.file.enhanced ? recording.file.add(emr_restoredc, fields.i32(level)) : recording.file.add(0x127, fields.u16(uint32_t(level)));
	});
	// Enhanced metafiles have no record that moves an origin; the one that sets it holds where it goes.
	for (const bool window : {true, false})
		wrap(window ? "OffsetWindowOrgEx" : "OffsetViewportOrgEx", 4, [window](Recording &recording) {
			if (!recording.file.enhanced) {
				record_plain(recording, window ? 0x20f : 0x211, "ww");
				return;
			}
			RecordFields fields;
			const auto &dc = recording.dc;
			fields.i32(int64_t(window ? dc.window_org_x : dc.viewport_org_x) + recording.call.i32(1));
			fields.i32(int64_t(window ? dc.window_org_y : dc.viewport_org_y) + recording.call.i32(2));
			recording.file.add(window ? emr_setwindoworgex : emr_setviewportorgex, fields);
		});
	for (const bool set : {true, false})
		wrap(set ? "SetWorldTransform" : "ModifyWorldTransform", set ? 2 : 3, [set](Recording &recording) {
			auto &call = recording.call;
			if (!recording.file.enhanced)
				return;
			RecordFields fields;
			if (call[1])
				fields.raw(call.read(call[1], 24));
			else
				fields.f32(1).f32(0).f32(0).f32(1).f32(0).f32(0);
			set ? recording.file.add(emr_setworldtransform, fields) : recording.file.add(emr_modifyworldtransform, fields.u32(call.u32(2)));
		});
	wrap("SelectObject", 2, [this](Recording &recording) {
		if (objects.region(recording.call[1])) {
			if (recording.file.enhanced) {
				const auto data = region_data(*objects.region(recording.call[1]));
				RecordFields fields;
				recording.file.add(emr_extselectcliprgn, fields.u32(uint32_t(data.size())).u32(5).raw(data.data()));
			}
			return;
		}
		const auto number = require_object(recording, objects, recording.call[1]);
		RecordFields fields;
		recording.file.enhanced ? recording.file.add(emr_selectobject, fields.u32(number)) : recording.file.add(meta_selectobject, fields.u16(number));
	});
	// An object deleted leaves the metafiles that hold it, and its number there goes to the next one made.
	registry.wrap("DeleteObject", 1, [this](ApiCall &call, const ApiHandler &previous) {
		if (objects.pen(call[0]) || objects.brush(call[0]) || objects.font(call[0]))
			for (const auto handle : recording_contexts) {
				const auto *dc = std::as_const(objects).dc(handle);
				const auto number = dc && dc->recorder ? dc->recorder->index(call[0]) : std::nullopt;
				if (!number || dc->pen == call[0] || dc->brush == call[0] || dc->font == call[0])
					continue;
				RecordFields fields;
				dc->recorder->enhanced ? dc->recorder->add(emr_deleteobject, fields.u32(*number)) :
					dc->recorder->add(meta_deleteobject, fields.u16(*number));
				dc->recorder->release(call[0]);
			}
		previous(call);
	});

	// ---- figures ----
	wrap("LineTo", 3, [this](Recording &recording) {
		const auto x = recording.call.i32(1), y = recording.call.i32(2);
		const auto [left, right] = std::minmax({x, recording.dc.position_x});
		const auto [top, bottom] = std::minmax({y, recording.dc.position_y});
		recording.cover_stroke(objects, {left, top, right + 1, bottom + 1});
		record_plain(recording, recording.file.enhanced ? emr_lineto : 0x213, "ww");
	});
	struct Box {
		const char *name;
		uint32_t enhanced, windows, extra;
	};
	for (const auto &shape : {Box{"Rectangle", emr_rectangle, 0x41b, 0}, Box{"Ellipse", emr_ellipse, 0x418, 0}, Box{"RoundRect", emr_roundrect, 0x61c, 2},
			Box{"Arc", emr_arc, 0x817, 4}, Box{"ArcTo", emr_arcto, none, 4}, Box{"Chord", emr_chord, 0x830, 4}, Box{"Pie", emr_pie, 0x81a, 4}})
		wrap(shape.name, 5 + shape.extra, [this, shape](Recording &recording) {
			const auto &call = recording.call;
			const auto [left, right] = std::minmax({call.i32(1), call.i32(3)});
			const auto [top, bottom] = std::minmax({call.i32(2), call.i32(4)});
			recording.cover_stroke(objects, {left, top, right, bottom});
			if (!recording.file.enhanced) {
				if (shape.windows != none)
					record_plain(recording, shape.windows, shape.extra == 4 ? "wwwwwwww" : shape.extra ? "wwwwww" : "wwww");
				return;
			}
			// The box of a record holds its last row and column.
			const int32_t edge = recording.dc.graphics_mode == 2 ? 0 : 1;
			RecordFields fields;
			fields.i32(left).i32(top).i32(int64_t(right) - edge).i32(int64_t(bottom) - edge);
			for (uint32_t i = 0; i < shape.extra; ++i)
				fields.u32(call.u32(5 + i));
			recording.file.add(shape.enhanced, fields);
		});
	wrap("AngleArc", 6, [this](Recording &recording) {
		const auto &call = recording.call;
		const auto radius = call.i32(3);
		recording.cover_stroke(objects, {call.i32(1) - radius, call.i32(2) - radius, call.i32(1) + radius + 1, call.i32(2) + radius + 1});
		if (recording.file.enhanced)
			record_plain(recording, emr_anglearc, "wwwdd");
	});
	struct Line {
		const char *name;
		uint32_t enhanced, windows;
	};
	for (const auto &line : {Line{"PolyBezier", emr_polybezier, none}, Line{"PolyBezierTo", emr_polybezierto, none}, Line{"Polygon", emr_polygon, meta_polygon},
			Line{"Polyline", emr_polyline, meta_polyline}, Line{"PolylineTo", emr_polylineto, none}})
		wrap(line.name, 3, [this, line](Recording &recording) {
			const auto &call = recording.call;
			Points points(call, call[1], call.u32(2));
			if (points.values.empty())
				return;
			RecordFields fields;
			if (recording.file.enhanced) {
				auto box = points.box;
				if (std::string_view(line.name).ends_with("To"))
					box = {std::min(box.left, recording.dc.position_x), std::min(box.top, recording.dc.position_y),
						std::max(box.right, recording.dc.position_x), std::max(box.bottom, recording.dc.position_y)};
				fields.rect(recording.cover_stroke(objects, {box.left, box.top, box.right + 1, box.bottom + 1})).u32(call.u32(2));
				points.write(fields, points.small);
				recording.file.add(line.enhanced + (points.small ? narrow_points : 0), fields);
			} else if (line.windows != none) {
				fields.u16(call.u32(2));
				points.write(fields, true);
				recording.file.add(line.windows, fields);
			}
		});
	for (const bool closed : {true, false})
		wrap(closed ? "PolyPolygon" : "PolyPolyline", 4, [this, closed](Recording &recording) {
			const auto &call = recording.call;
			const auto figures = call.u32(3);
			if (!figures || figures > 65536)
				throw uint32_t(87);
			const auto counts = call.read(call[2], size_t(figures) * 4);
			uint64_t total = 0;
			for (uint32_t i = 0; i < figures; ++i)
				total += call.load<uint32_t>(call[2] + uint64_t(i) * 4);
			Points points(call, call[1], total);
			RecordFields fields;
			if (recording.file.enhanced) {
				const auto &box = points.box;
				fields.rect(recording.cover_stroke(objects, {box.left, box.top, box.right + 1, box.bottom + 1})).u32(figures).u32(uint32_t(total)).raw(counts);
				points.write(fields, points.small);
				recording.file.add((closed ? emr_polypolygon : emr_polypolyline) + (points.small ? narrow_points : 0), fields);
				return;
			}
			if (closed) {
				fields.u16(figures);
				for (uint32_t i = 0; i < figures; ++i)
					fields.u16(call.load<uint32_t>(call[2] + uint64_t(i) * 4));
				points.write(fields, true);
				recording.file.add(meta_polypolygon, fields);
				return;
			}
			for (uint64_t i = 0, first = 0; i < figures; ++i) {
				const auto count = call.load<uint32_t>(call[2] + i * 4);
				RecordFields line;
				line.u16(count);
				for (uint64_t value = first * 2; value < (first + count) * 2; ++value)
					line.u16(uint32_t(points.values[value]));
				recording.file.add(meta_polyline, line);
				first += count;
			}
		});
	wrap("PolyDraw", 4, [this](Recording &recording) {
		const auto &call = recording.call;
		if (!recording.file.enhanced || !call.u32(3))
			return;
		Points points(call, call[1], call.u32(3));
		RecordFields fields;
		fields.rect(recording.cover_stroke(objects, {points.box.left, points.box.top, points.box.right + 1, points.box.bottom + 1})).u32(call.u32(3));
		points.write(fields, false);
		recording.file.add(emr_polydraw, fields.raw(call.read(call[2], call.u32(3))));
	});
	for (const auto &[name, type] : {std::pair{"FillPath", emr_fillpath}, std::pair{"StrokePath", emr_strokepath}, std::pair{"StrokeAndFillPath", emr_strokeandfillpath}})
		wrap(name, 1, [this, type](Recording &recording) {
			if (!recording.file.enhanced || !recording.dc.path)
				return;
			// The path is kept in the units the context draws in: pixels of a mapped one.
			DesktopRect box{INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN};
			for (const auto &figure : recording.dc.path->figures)
				for (const auto &point : figure) {
					const auto x = int32_t(std::lround(point[0])), y = int32_t(std::lround(point[1]));
					box = {std::min(box.left, x), std::min(box.top, y), std::max(box.right, x + 1), std::max(box.bottom, y + 1)};
				}
			if (box.left > box.right)
				return;
			if (!recording.dc.mapped)
				box = {box.left + recording.dc.user_dx, box.top + recording.dc.user_dy, box.right + recording.dc.user_dx, box.bottom + recording.dc.user_dy};
			recording.file.cover(box);
			RecordFields fields;
			recording.file.add(type, fields.rect({box.left, box.top, box.right - 1, box.bottom - 1}));
		});

	// ---- regions ----
	for (const bool frame : {false, true})
		wrap(frame ? "FrameRgn" : "FillRgn", frame ? 5 : 3, [this, frame](Recording &recording) {
			const auto &call = recording.call;
			const auto *region = objects.region(call[1]);
			if (!region)
				throw uint32_t(6);
			if (!recording.file.enhanced)
				return;
			const auto number = require_object(recording, objects, call[2]);
			const auto data = region_data(*region);
			RecordFields fields;
			fields.rect(recording.cover(region->bounds())).u32(uint32_t(data.size())).u32(number);
			if (frame)
				fields.u32(call.u32(3)).u32(call.u32(4));
			recording.file.add(frame ? emr_framergn : emr_fillrgn, fields.raw(data.data()));
		});
	for (const bool extended : {false, true})
		wrap(extended ? "ExtSelectClipRgn" : "SelectClipRgn", extended ? 3 : 2, [this, extended](Recording &recording) {
			const auto &call = recording.call;
			const auto *region = objects.region(call[1]);
			if (call[1] && !region)
				throw uint32_t(6);
			if (!recording.file.enhanced)
				return;
			RecordFields data;
			if (region)
				data = region_data(*region);
			RecordFields fields;
			recording.file.add(emr_extselectcliprgn, fields.u32(uint32_t(data.size())).u32(extended ? call.u32(2) : 5).raw(data.data()));
		});
}

}
