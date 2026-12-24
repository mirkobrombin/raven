#include "event.h"
#include "gstreamer.h"
#include "kernel_context.h"
#include "media_caps.h"
#include "media_encoder.h"
#include "media_object.h"
#include "threads.h"

#include <algorithm>
#include <initializer_list>
#include <string>

namespace raven {

namespace {

constexpr uint32_t most_tracks = 16, largest_sample = 256 << 20;

// A media file the guest makes.
class GuestMovie : public MediaObject {
public:
	std::unique_ptr<MediaEncoder> encoder;
	// What the program hands over.
	std::vector<RavenMediaStreamAbout> given;
	// The next bytes of the file, when the guest asked about them and has not taken them yet.
	std::optional<MediaEncoder::Piece> next;
};

// The first of some elements the host has. Hosts differ in the encoders they come with.
struct Encoder {
	const char *element, *chain;
	// What the bitrate is called and how many bits its unit has.
	const char *bitrate = nullptr;
	uint32_t unit = 1;
};

// `parser` puts the stream in the form the file wants; hosts without it have encoders that do so themselves.
std::optional<std::string> encoder_of(std::initializer_list<Encoder> encoders, uint32_t bits_per_second, const char *parser = nullptr)
{
	for (const auto &encoder : encoders)
		if (gst_has_element(encoder.element)) {
			std::string chain = encoder.chain;
			if (encoder.bitrate && bits_per_second)
				chain += std::string(" ") + encoder.bitrate + "=" + std::to_string(std::max(bits_per_second / encoder.unit, 1U));
			return parser && gst_has_element(parser) ? chain + " ! " + parser : chain;
		}
	return std::nullopt;
}

std::optional<std::string> video_encoder(const RavenMediaStreamAbout &kept)
{
	const uint32_t bits = kept.bits_per_second;
	switch (kept.format) {
	case RAVEN_MEDIA_H264:
		return encoder_of({{"x264enc", "x264enc speed-preset=veryfast", "bitrate", 1000}, {"openh264enc", "openh264enc", "bitrate"}}, bits, "h264parse");
	case RAVEN_MEDIA_H265:
		return encoder_of({{"x265enc", "x265enc speed-preset=veryfast", "bitrate", 1000}}, bits, "h265parse");
	case RAVEN_MEDIA_MPEG4:
		return encoder_of({{"avenc_mpeg4", "avenc_mpeg4", "bitrate"}}, bits, "mpeg4videoparse");
	case RAVEN_MEDIA_H263:
		return encoder_of({{"avenc_h263", "avenc_h263", "bitrate"}}, bits);
	case RAVEN_MEDIA_WMV1:
		return encoder_of({{"avenc_wmv1", "avenc_wmv1", "bitrate"}}, bits);
	// Newer versions have no encoder outside Windows; every player that knows them knows this one.
	case RAVEN_MEDIA_WMV2: case RAVEN_MEDIA_WMV3: case RAVEN_MEDIA_VC1:
		return encoder_of({{"avenc_wmv2", "avenc_wmv2", "bitrate"}}, bits);
	case RAVEN_MEDIA_MJPEG:
		return encoder_of({{"jpegenc", "jpegenc"}}, 0);
	default:
		return std::nullopt;
	}
}

std::optional<std::string> sound_encoder(const RavenMediaStreamAbout &kept)
{
	const uint32_t bits = kept.bits_per_second;
	switch (kept.format) {
	case RAVEN_MEDIA_AAC:
		return encoder_of({{"fdkaacenc", "fdkaacenc", "bitrate"}, {"avenc_aac", "avenc_aac", "bitrate"}, {"voaacenc", "voaacenc", "bitrate"}}, bits,
			"aacparse");
	case RAVEN_MEDIA_MP3:
		return encoder_of({{"lamemp3enc", "lamemp3enc target=bitrate cbr=true", "bitrate", 1000}, {"avenc_libmp3lame", "avenc_libmp3lame", "bitrate"}}, bits,
			"mpegaudioparse");
	case RAVEN_MEDIA_AC3:
		return encoder_of({{"avenc_ac3", "avenc_ac3", "bitrate"}}, bits, "ac3parse");
	case RAVEN_MEDIA_WMA2: case RAVEN_MEDIA_WMA3:
		return encoder_of({{"avenc_wmav2", "avenc_wmav2", "bitrate"}}, bits);
	default:
		return std::nullopt;
	}
}

bool raw(uint32_t format) { return format && format < RAVEN_MEDIA_H264; }
