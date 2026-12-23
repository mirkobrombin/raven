#include "child_process.h"
#include "event.h"
#include "kernel_context.h"
#include "media_decoder.h"
#include "raven_media.h"
#include "threads.h"

#include <cstring>
#include <map>
#include <string>

namespace raven {

namespace {

constexpr uint32_t most_streams = 64, largest_feed = 1 << 20;

// A file the guest reads media from.
class GuestMedia : public KernelObject {
public:
	// The decoder works on threads of the host, so guest threads that wait for its news do not wait for each other.
	const HostWait working;
	std::unique_ptr<MediaDecoder> decoder;
	// The next sample of a stream the guest asked about and has not taken yet.
	std::map<uint32_t, MediaSample> next;
};

struct RawFormat {
	uint32_t code;
	const char *name;
};

constexpr RawFormat raw_video[]{{RAVEN_MEDIA_BGRX, "BGRx"}, {RAVEN_MEDIA_BGRA, "BGRA"}, {RAVEN_MEDIA_BGR, "BGR"}, {RAVEN_MEDIA_BGR16, "RGB16"},
	{RAVEN_MEDIA_NV12, "NV12"}, {RAVEN_MEDIA_I420, "I420"}, {RAVEN_MEDIA_YV12, "YV12"}, {RAVEN_MEDIA_YUY2, "YUY2"}, {RAVEN_MEDIA_UYVY, "UYVY"},
	{RAVEN_MEDIA_P010, "P010_10LE"}};

uint32_t version_of(const MediaStream &stream, std::initializer_list<uint32_t> codes)
{
	const size_t index = stream.version > 0 ? size_t(stream.version) - 1 : 0;
	return index < codes.size() ? codes.begin()[index] : uint32_t(RAVEN_MEDIA_UNKNOWN);
}

uint32_t format_of(const MediaStream &stream)
{
	static const std::map<std::string_view, uint32_t> names{{"video/x-h264", RAVEN_MEDIA_H264}, {"video/x-h265", RAVEN_MEDIA_H265},
		{"image/jpeg", RAVEN_MEDIA_MJPEG}, {"video/x-vp8", RAVEN_MEDIA_VP8}, {"video/x-vp9", RAVEN_MEDIA_VP9}, {"video/x-av1", RAVEN_MEDIA_AV1},
		{"video/x-theora", RAVEN_MEDIA_THEORA}, {"video/x-h263", RAVEN_MEDIA_H263}, {"audio/x-ac3", RAVEN_MEDIA_AC3}, {"audio/x-eac3", RAVEN_MEDIA_EAC3},
		{"audio/x-dts", RAVEN_MEDIA_DTS}, {"audio/x-flac", RAVEN_MEDIA_FLAC}, {"audio/x-alac", RAVEN_MEDIA_ALAC}, {"audio/x-opus", RAVEN_MEDIA_OPUS},
		{"audio/x-vorbis", RAVEN_MEDIA_VORBIS}, {"audio/AMR", RAVEN_MEDIA_AMR}};
	if (stream.name == "video/x-raw") {
		for (const auto &raw : raw_video)
			if (stream.sample_format == raw.name)
				return raw.code;
		return RAVEN_MEDIA_NV12;
	}
	if (stream.name == "audio/x-raw")
		return stream.sample_format.starts_with("F") ? RAVEN_MEDIA_FLOAT : RAVEN_MEDIA_PCM;
	if (stream.name == "video/mpeg")
		return version_of(stream, {RAVEN_MEDIA_MPEG1, RAVEN_MEDIA_MPEG2, RAVEN_MEDIA_UNKNOWN, RAVEN_MEDIA_MPEG4});
	if (stream.name == "audio/mpeg")
		return stream.version != 1 ? RAVEN_MEDIA_AAC : stream.layer == 3 ? RAVEN_MEDIA_MP3 : RAVEN_MEDIA_MP2;
	if (stream.name == "audio/x-wma")
		return version_of(stream, {RAVEN_MEDIA_UNKNOWN, RAVEN_MEDIA_WMA2, RAVEN_MEDIA_WMA3, RAVEN_MEDIA_WMA_LOSSLESS});
	if (stream.name == "video/x-wmv")
		return stream.sample_format == "WVC1" ? uint32_t(RAVEN_MEDIA_VC1) : version_of(stream, {RAVEN_MEDIA_WMV1, RAVEN_MEDIA_WMV2, RAVEN_MEDIA_WMV3});
	const auto found = names.find(stream.name);
	return found == names.end() ? uint32_t(RAVEN_MEDIA_UNKNOWN) : found->second;
}

// The bits of a raw sample: the digits in names such as S16LE and F32LE.
uint32_t bits_of(const MediaStream &stream)
{
	const auto digit = stream.sample_format.find_first_of("0123456789");
	return stream.name == "audio/x-raw" && digit != std::string::npos ? uint32_t(std::stoul(stream.sample_format.substr(digit))) : uint32_t(stream.depth);
}
