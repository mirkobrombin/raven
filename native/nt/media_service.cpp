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

// The caps of what a stream is decoded into; none for a format its kind of stream does not have.
std::optional<std::string> caps_of(const RavenMediaChoice &choice, bool video)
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

template <typename Value> std::span<const uint8_t> bytes_of(const Value &value) { return {reinterpret_cast<const uint8_t *>(&value), sizeof value}; }

int64_t units(int64_t nanoseconds) { return nanoseconds < 0 ? -1 : nanoseconds / 100; }

uint32_t state_code(MediaDecoder::State state)
{
	switch (state) {
	case MediaDecoder::State::ready: return RAVEN_MEDIA_READY;
	case MediaDecoder::State::ended: return RAVEN_MEDIA_ENDED;
	case MediaDecoder::State::failed: return RAVEN_MEDIA_FAILED;
	default: return RAVEN_MEDIA_WAITING;
	}
}

}
