#pragma once

#include "raven_media.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace raven {

// The format of raven_media.h that GStreamer calls so; NV12 for one that is not there.
uint32_t raw_video_format(std::string_view name);
// GStreamer's caps of a raw format, as a stream is decoded into it or comes from the program; none for a format its kind of stream does
// not have.
std::optional<std::string> raw_media_caps(const RavenMediaChoice &choice, bool video);

// A picture in three planes, whose colour lines GStreamer keeps at whole double words of their own and Windows at half of a line of
// light: they differ for some widths. Both turn one picture from the one layout into the other, and leave every other format alone.
void picture_for_windows(std::vector<uint8_t> &bytes, uint32_t format, uint32_t width, uint32_t height);
void picture_for_gstreamer(std::vector<uint8_t> &bytes, uint32_t format, uint32_t width, uint32_t height);

}
