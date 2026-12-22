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
	{"SelectClipPath", emr_selectclippath, none, "d"},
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
