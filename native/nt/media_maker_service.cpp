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

// The caps with the members a decoder's choice does not have.
std::optional<std::string> given_caps(const RavenMediaStreamAbout &given)
{
	if (!raw(given.format)) {
		if (given.video && (given.format == RAVEN_MEDIA_H264 || given.format == RAVEN_MEDIA_H265))
			return std::string(given.format == RAVEN_MEDIA_H264 ? "video/x-h264" : "video/x-h265") + ",stream-format=byte-stream,alignment=au";
		return std::nullopt;
	}
	auto caps = raw_media_caps({RAVEN_MEDIA_DECODED, given.format, given.width, given.height, given.rate, given.channels, given.bits, 0}, given.video);
	if (!caps || (given.video ? !given.width || !given.height : !given.rate || !given.channels))
		return std::nullopt;
	if (given.video)
		*caps += ",framerate=" + (given.rate_numerator && given.rate_denominator ?
			std::to_string(given.rate_numerator) + "/" + std::to_string(given.rate_denominator) : std::string("0/1"));
	return caps;
}

std::optional<MediaTrack> track_of(const RavenMediaTrack &wanted)
{
	const auto &given = wanted.given, &kept = wanted.kept;
	const auto caps = given_caps(given);
	if (!caps || !given.video != !kept.video)
		return std::nullopt;
	if (!raw(given.format))
		return given.format == kept.format ? std::optional(MediaTrack{*caps, given.format == RAVEN_MEDIA_H264 ? "h264parse" : "h265parse"}) : std::nullopt;
	// Only pictures that come at another rate than the file has go through videorate, which shows the last one twice at the end.
	const bool same_rate = !kept.rate_numerator || !kept.rate_denominator || (given.rate_numerator && given.rate_denominator &&
		uint64_t(given.rate_numerator) * kept.rate_denominator == uint64_t(kept.rate_numerator) * given.rate_denominator);
	std::string change = given.video ? std::string("videoconvert ! videoscale") + (same_rate ? "" : " ! videorate") : "audioconvert ! audioresample";
	if (raw(kept.format)) {
		const auto raw_caps = raw_media_caps({RAVEN_MEDIA_DECODED, kept.format, kept.width, kept.height, kept.rate, kept.channels, kept.bits, 0}, kept.video);
		return raw_caps ? std::optional(MediaTrack{*caps, change + " ! " + *raw_caps}) : std::nullopt;
	}
	const auto encoder = kept.video ? video_encoder(kept) : sound_encoder(kept);
	if (!encoder)
		return std::nullopt;
	if (kept.video && kept.width && kept.height)
		change += " ! video/x-raw,width=" + std::to_string(kept.width) + ",height=" + std::to_string(kept.height);
	if (kept.video && kept.rate_numerator && kept.rate_denominator)
		change += std::string(kept.width && kept.height ? "" : " ! video/x-raw") + ",framerate=" + std::to_string(kept.rate_numerator) + "/" +
			std::to_string(kept.rate_denominator);
	if (!kept.video && kept.rate && kept.channels)
		change += " ! audio/x-raw,rate=" + std::to_string(kept.rate) + ",channels=" + std::to_string(kept.channels);
	return MediaTrack{*caps, change + (kept.video ? " ! videoconvert ! " : " ! audioconvert ! ") + *encoder};
}

// The element that makes the file; none when the host has none that does.
std::optional<std::string> element_of(uint32_t file)
{
	const auto first = [](std::initializer_list<const char *> names) -> std::optional<std::string> {
		const auto found = std::ranges::find_if(names, gst_has_element);
		return found == names.end() ? std::nullopt : std::optional<std::string>(*found);
	};
	switch (file) {
	case RAVEN_MEDIA_FILE_MP4: return first({"mp4mux"});
	case RAVEN_MEDIA_FILE_FRAGMENTED_MP4: return gst_has_element("mp4mux") ? std::optional<std::string>("mp4mux fragment-duration=1000") : std::nullopt;
	case RAVEN_MEDIA_FILE_3GP: return first({"3gppmux"});
	case RAVEN_MEDIA_FILE_ASF: return first({"asfmux", "avmux_asf"});
	case RAVEN_MEDIA_FILE_AVI: return first({"avimux", "avmux_avi"});
	case RAVEN_MEDIA_FILE_WAVE: return first({"wavenc"});
	// The stream is the file. The parser has each block of AAC say what it is, as nothing around it does.
	case RAVEN_MEDIA_FILE_MP3: case RAVEN_MEDIA_FILE_AC3: return "identity";
	case RAVEN_MEDIA_FILE_ADTS: return "capsfilter caps=audio/mpeg,stream-format=adts";
	default: return std::nullopt;
	}
}

uint32_t state_code(MediaEncoder::State state)
{
	switch (state) {
	case MediaEncoder::State::ready: return RAVEN_MEDIA_READY;
	case MediaEncoder::State::ended: return RAVEN_MEDIA_ENDED;
	case MediaEncoder::State::failed: return RAVEN_MEDIA_FAILED;
	default: return RAVEN_MEDIA_WAITING;
	}
}

int64_t nanoseconds(int64_t units) { return units < 0 || units > INT64_MAX / 100 ? -1 : units * 100; }

}
