#pragma once

#include "mapping.h"

#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace raven {

// The fields of a metafile record, in the order they are written: little-endian numbers without padding.
class RecordFields {
public:
	RecordFields &u16(uint32_t value) { return put(uint16_t(value)); }
	RecordFields &u32(uint32_t value) { return put(value); }
	RecordFields &i32(int64_t value) { return put(int32_t(value)); }
	RecordFields &f32(double value) { return put(float(value)); }
	RecordFields &rect(const DesktopRect &rect) { return i32(rect.left).i32(rect.top).i32(rect.right).i32(rect.bottom); }
	RecordFields &raw(std::span<const uint8_t> more)
	{
		bytes.insert(bytes.end(), more.begin(), more.end());
		return *this;
	}
	RecordFields &align(size_t unit)
	{
		bytes.resize((bytes.size() + unit - 1) / unit * unit);
		return *this;
	}
	size_t size() const { return bytes.size(); }
	const std::vector<uint8_t> &data() const { return bytes; }

private:
	template <typename Value> RecordFields &put(Value value)
	{
		const auto at = bytes.size();
		bytes.resize(at + sizeof value);
		std::memcpy(bytes.data() + at, &value, sizeof value);
		return *this;
	}
	std::vector<uint8_t> bytes;
};

// The records a metafile context has collected: of an enhanced metafile (EMR_*) or of one of 16-bit Windows (META_*).
class MetafileRecorder {
public:
	MetafileRecorder(bool enhanced, const DeviceSize &device, std::optional<DesktopRect> frame, std::u16string description, uint64_t cookie);

	const bool enhanced;
	const DeviceSize device;
	// What the creator of the context keeps with it until it is closed.
	const uint64_t cookie;

	void add(uint32_t type, const RecordFields &fields = {});
	// Grows the bounds of the picture by the pixels of a rectangle, whose right and bottom edges are not part of it.
	void cover(const DesktopRect &pixels);

	// The number a GDI object has in the metafile, none when it is not there; hold gives it one, the first that is free.
	std::optional<uint32_t> index(uint64_t object) const;
	uint32_t hold(uint64_t object);
	void release(uint64_t object);

	// The file the records make, which ends the recording.
	std::vector<uint8_t> finish() const;

private:
	std::vector<uint8_t> finish_enhanced() const;
	std::vector<uint8_t> finish_windows() const;

	std::optional<DesktopRect> frame, bounds{};
	std::u16string description;
	std::vector<uint8_t> records;
	uint32_t count = 0, largest = 0;
	// The objects by their number; an enhanced metafile keeps number zero for itself.
	std::vector<uint64_t> objects;
};

inline constexpr uint32_t emr_header = 1, emr_polybezier = 2, emr_polygon = 3, emr_polyline = 4, emr_polybezierto = 5, emr_polylineto = 6,
	emr_polypolyline = 7, emr_polypolygon = 8, emr_setwindowextex = 9, emr_setwindoworgex = 10, emr_setviewportextex = 11,
	emr_setviewportorgex = 12, emr_setbrushorgex = 13, emr_eof = 14, emr_setpixelv = 15, emr_setmapperflags = 16, emr_setmapmode = 17,
	emr_setbkmode = 18, emr_setpolyfillmode = 19, emr_setrop2 = 20, emr_setstretchbltmode = 21, emr_settextalign = 22,
	emr_settextcolor = 24, emr_setbkcolor = 25, emr_offsetcliprgn = 26, emr_movetoex = 27, emr_setmetargn = 28, emr_excludecliprect = 29,
	emr_intersectcliprect = 30, emr_scaleviewportextex = 31, emr_scalewindowextex = 32, emr_savedc = 33, emr_restoredc = 34,
	emr_setworldtransform = 35, emr_modifyworldtransform = 36, emr_selectobject = 37, emr_createpen = 38, emr_createbrushindirect = 39,
	emr_deleteobject = 40, emr_anglearc = 41, emr_ellipse = 42, emr_rectangle = 43, emr_roundrect = 44, emr_arc = 45, emr_chord = 46,
	emr_pie = 47, emr_extfloodfill = 53, emr_lineto = 54, emr_arcto = 55, emr_polydraw = 56, emr_setarcdirection = 57,
	emr_setmiterlimit = 58, emr_beginpath = 59, emr_endpath = 60, emr_closefigure = 61, emr_fillpath = 62, emr_strokeandfillpath = 63,
	emr_strokepath = 64, emr_flattenpath = 65, emr_widenpath = 66, emr_selectclippath = 67, emr_abortpath = 68, emr_gdicomment = 70,
	emr_fillrgn = 71, emr_framergn = 72, emr_extselectcliprgn = 75, emr_bitblt = 76, emr_stretchblt = 77, emr_maskblt = 78, emr_plgblt = 79,
	emr_setdibitstodevice = 80,
	emr_stretchdibits = 81, emr_extcreatefontindirectw = 82, emr_exttextouta = 83, emr_exttextoutw = 84,
	emr_createmonobrush = 93, emr_createdibpatternbrushpt = 94, emr_extcreatepen = 95, emr_alphablend = 114, emr_setlayout = 115, emr_transparentblt = 116,
	emr_gradientfill = 118;

inline constexpr uint32_t meta_eof = 0, meta_selectobject = 0x12d, meta_deleteobject = 0x1f0, meta_createpen = 0x2fa,
	meta_createfont = 0x2fb, meta_createbrush = 0x2fc, meta_dibpatternbrush = 0x142, meta_patblt = 0x61d, meta_polygon = 0x324,
	meta_polyline = 0x325, meta_polypolygon = 0x538, meta_textout = 0x521, meta_exttextout = 0xa32, meta_dibstretchblt = 0xb41,
	meta_stretchdib = 0xf43, meta_setdibtodev = 0xd33, meta_escape = 0x626;

}
