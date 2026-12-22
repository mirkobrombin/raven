#include "metafile.h"

#include <algorithm>
#include <cmath>

namespace raven {

MetafileRecorder::MetafileRecorder(bool enhanced, const DeviceSize &device, std::optional<DesktopRect> frame, std::u16string description, uint64_t cookie) :
	enhanced(enhanced), device(device), cookie(cookie), frame(frame), description(std::move(description))
{
	if (enhanced)
		objects.push_back(0);
}

void MetafileRecorder::add(uint32_t type, const RecordFields &fields)
{
	RecordFields record;
	if (enhanced)
		record.u32(type).u32(uint32_t(8 + (fields.size() + 3) / 4 * 4)).raw(fields.data()).align(4);
	else
		record.u32(uint32_t(3 + (fields.size() + 1) / 2)).u16(type).raw(fields.data()).align(2);
	records.insert(records.end(), record.data().begin(), record.data().end());
	++count;
	largest = std::max(largest, uint32_t(record.size()));
}

void MetafileRecorder::cover(const DesktopRect &pixels)
{
	if (pixels.left >= pixels.right || pixels.top >= pixels.bottom)
		return;
	if (!bounds) {
		bounds = pixels;
		return;
	}
	bounds->left = std::min(bounds->left, pixels.left);
	bounds->top = std::min(bounds->top, pixels.top);
	bounds->right = std::max(bounds->right, pixels.right);
	bounds->bottom = std::max(bounds->bottom, pixels.bottom);
}

std::optional<uint32_t> MetafileRecorder::index(uint64_t object) const
{
	const auto found = object ? std::find(objects.begin(), objects.end(), object) : objects.end();
	return found == objects.end() ? std::nullopt : std::optional(uint32_t(found - objects.begin()));
}

uint32_t MetafileRecorder::hold(uint64_t object)
{
	const auto free = std::find(objects.begin() + (enhanced ? 1 : 0), objects.end(), 0);
	const auto number = uint32_t(free - objects.begin());
	if (free == objects.end())
		objects.push_back(object);
	else
		*free = object;
	return number;
}

void MetafileRecorder::release(uint64_t object)
{
	if (const auto number = index(object))
		objects[*number] = 0;
}

std::vector<uint8_t> MetafileRecorder::finish() const
{
	return enhanced ? finish_enhanced() : finish_windows();
}

std::vector<uint8_t> MetafileRecorder::finish_enhanced() const
{
	// ENHMETAHEADER with the fields of its last version, then the description.
	constexpr uint32_t header_size = 108;
	const auto text_size = uint32_t(description.size() * 2), first = (header_size + text_size + 3) / 4 * 4, last = 20U;
	// The bounds are the pixels drawn on, the last ones included, and the frame the same in hundredths of a millimetre.
	DesktopRect pixels{0, 0, -1, -1};
	if (bounds)
		pixels = {bounds->left, bounds->top, bounds->right - 1, bounds->bottom - 1};
	const auto hundredths = [](int32_t pixel, int32_t millimetres, int32_t extent) {
		return int32_t(std::lround(double(pixel) * millimetres * 100 / std::max(extent, 1)));
	};
	const DesktopRect picture = frame ? *frame : DesktopRect{hundredths(pixels.left, device.millimetres_x, device.pixels_x),
		hundredths(pixels.top, device.millimetres_y, device.pixels_y), hundredths(pixels.right, device.millimetres_x, device.pixels_x),
		hundredths(pixels.bottom, device.millimetres_y, device.pixels_y)};
	RecordFields file;
	file.u32(emr_header).u32(first).rect(pixels).rect(picture).u32(0x464d4520).u32(0x10000);
	file.u32(uint32_t(first + records.size() + last)).u32(count + 2).u16(uint32_t(objects.size())).u16(0);
	file.u32(uint32_t(description.size())).u32(description.empty() ? 0 : header_size).u32(0);
	file.i32(device.pixels_x).i32(device.pixels_y).i32(device.millimetres_x).i32(device.millimetres_y);
	file.u32(0).u32(0).u32(0).i32(int64_t(device.millimetres_x) * 1000).i32(int64_t(device.millimetres_y) * 1000);
	for (const auto unit : description)
		file.u16(unit);
	file.align(4).raw(records);
	file.u32(emr_eof).u32(last).u32(0).u32(16).u32(last);
	return file.data();
}

std::vector<uint8_t> MetafileRecorder::finish_windows() const
{
	RecordFields file;
	const auto size = uint32_t((18 + records.size() + 6) / 2);
	file.u16(1).u16(9).u16(0x300).u32(size).u16(uint32_t(objects.size())).u32(std::max(largest, 6U) / 2).u16(0);
	file.raw(records).u32(3).u16(meta_eof);
	return file.data();
}

}
