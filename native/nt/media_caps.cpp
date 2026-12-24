#include "media_caps.h"

#include <algorithm>

namespace raven {

namespace {

struct RawFormat {
	uint32_t code;
	const char *name;
};

constexpr RawFormat raw_video[]{{RAVEN_MEDIA_BGRX, "BGRx"}, {RAVEN_MEDIA_BGRA, "BGRA"}, {RAVEN_MEDIA_BGR, "BGR"}, {RAVEN_MEDIA_BGR16, "RGB16"},
	{RAVEN_MEDIA_NV12, "NV12"}, {RAVEN_MEDIA_I420, "I420"}, {RAVEN_MEDIA_YV12, "YV12"}, {RAVEN_MEDIA_YUY2, "YUY2"}, {RAVEN_MEDIA_UYVY, "UYVY"},
	{RAVEN_MEDIA_P010, "P010_10LE"}};

struct Planes {
	size_t light, lines, windows, gstreamer;
};

// The bytes of light, the lines of both colours together and how long they are in each layout; none where the layouts are the same.
std::optional<Planes> planes_of(uint32_t format, uint32_t width, uint32_t height)
{
	const size_t stride = (size_t(width) + 3) & ~size_t(3), lines = (size_t(height) + 1) & ~size_t(1);
	const Planes planes{stride * lines, lines, stride / 2, ((size_t(width) + 1) / 2 + 3) & ~size_t(3)};
	if ((format != RAVEN_MEDIA_I420 && format != RAVEN_MEDIA_YV12) || planes.windows == planes.gstreamer)
		return std::nullopt;
	return planes;
}

void lay_out(std::vector<uint8_t> &bytes, const Planes &planes, size_t from, size_t to)
{
	if (bytes.size() < planes.light + planes.lines * from)
		return;
	std::vector<uint8_t> laid(planes.light + planes.lines * to);
	std::copy_n(bytes.begin(), planes.light, laid.begin());
	for (size_t line = 0; line < planes.lines; ++line)
		std::copy_n(bytes.begin() + ptrdiff_t(planes.light + line * from), std::min(from, to), laid.begin() + ptrdiff_t(planes.light + line * to));
	bytes = std::move(laid);
}

}

void picture_for_windows(std::vector<uint8_t> &bytes, uint32_t format, uint32_t width, uint32_t height)
{
	if (const auto planes = planes_of(format, width, height))
		lay_out(bytes, *planes, planes->gstreamer, planes->windows);
}

void picture_for_gstreamer(std::vector<uint8_t> &bytes, uint32_t format, uint32_t width, uint32_t height)
{
	if (const auto planes = planes_of(format, width, height))
		lay_out(bytes, *planes, planes->windows, planes->gstreamer);
}

uint32_t raw_video_format(std::string_view name)
{
	for (const auto &raw : raw_video)
		if (name == raw.name)
			return raw.code;
	return RAVEN_MEDIA_NV12;
}

std::optional<std::string> raw_media_caps(const RavenMediaChoice &choice, bool video)
{
	const auto with = [](std::string caps, const char *member, uint32_t value) {
		return value ? caps + ',' + member + '=' + std::to_string(value) : caps;
	};
	if (video) {
		for (const auto &raw : raw_video)
			if (raw.code == choice.format)
				return with(with(std::string("video/x-raw,format=") + raw.name, "width", choice.width), "height", choice.height);
		return std::nullopt;
	}
	std::string format;
	if (choice.format == RAVEN_MEDIA_FLOAT && (!choice.bits || choice.bits == 32))
		format = "F32LE";
	else if (choice.format == RAVEN_MEDIA_PCM && (choice.bits == 16 || choice.bits == 24 || choice.bits == 32))
		format = "S" + std::to_string(choice.bits) + "LE";
	else if (choice.format == RAVEN_MEDIA_PCM && (!choice.bits || choice.bits == 8))
		format = choice.bits ? "U8" : "S16LE";
	else
		return std::nullopt;
	return with(with("audio/x-raw,layout=interleaved,format=" + format, "rate", choice.rate), "channels", choice.channels);
}

}
