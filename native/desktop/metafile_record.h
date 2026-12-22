#pragma once

#include "mapped_api.h"
#include "metafile.h"

#include <functional>
#include <string_view>

namespace raven {

// A drawing call on a metafile context, before it is answered.
struct Recording {
	ApiCall &call;
	DesktopDC &dc;
	MetafileRecorder &file;

	// The pixels a rectangle in logical units covers, which grow the bounds of the picture; as an enhanced record holds them, with the
	// last ones included.
	DesktopRect cover(const DesktopRect &logical, int32_t around = 0) const;
	// The same with half the width of the pen around it.
	DesktopRect cover_stroke(const DesktopObjects &objects, const DesktopRect &logical) const;
};

using RecordBody = std::function<void(Recording &)>;

// Puts a recording in front of a call whose context is its first argument, for the metafile contexts.
void wrap_recorded(ApiRegistry &registry, DesktopObjects &objects, std::string_view name, uint32_t arguments, RecordBody body);

// The number of an object in the metafile, which gets a record that creates it when it has none yet; stock objects have numbers of their
// own in an enhanced metafile. None for a handle that is no pen, brush or font.
std::optional<uint32_t> record_object(MetafileRecorder &file, DesktopObjects &objects, uint64_t handle);

// A device-independent bitmap of 32 bits a pixel, its rows from the bottom up: BITMAPINFOHEADER, then the pixels.
struct RecordedImage {
	int32_t width = 0, height = 0;
	std::vector<uint32_t> pixels{};
	std::vector<uint8_t> header() const;
	std::vector<uint8_t> bits() const;
};
// A part of a monochrome bitmap, white where it is set and black where it is not.
RecordedImage read_mask(const DesktopObjects &objects, uint64_t handle, int32_t x, int32_t y, int32_t width, int32_t height);
// What a transfer reads from a context, in the colours the destination gives a monochrome one.
RecordedImage read_image(DesktopObjects &objects, DesktopDC &source, const DesktopDC &destination, int32_t x, int32_t y, int32_t width, int32_t height);

}
