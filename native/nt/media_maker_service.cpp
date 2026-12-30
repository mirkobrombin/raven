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

	// Takes the next piece unless one waits already; whether there is one now.
	MediaEncoder::State look()
	{
		MediaEncoder::Piece piece;
		const auto state = next ? MediaEncoder::State::ready : encoder->take(piece);
		if (!next && state == MediaEncoder::State::ready)
			next = std::move(piece);
		return state;
	}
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

// The configuration of an AAC decoder: the program's own, or the one of the low complexity profile at the rate and the channels it says.
std::optional<std::string> aac_configuration(const RavenMediaStreamAbout &given)
{
	static constexpr uint32_t rates[] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};
	uint32_t bytes = given.aac_configuration;
	if (!bytes) {
		const auto rate = std::ranges::find(rates, given.rate);
		if (rate == std::end(rates) || !given.channels || given.channels > 8 || given.channels == 7)
			return std::nullopt;
		const uint32_t bits = 2U << 11 | uint32_t(rate - rates) << 7 | (given.channels == 8 ? 7 : given.channels) << 3;
		bytes = bits >> 8 | (bits & 0xff) << 8;
	}
	std::string digits;
	for (uint32_t index = 0; index < (bytes >> 16 ? 4U : 2U); ++index)
		for (const uint32_t half : {bytes >> (index * 8 + 4) & 15, bytes >> (index * 8) & 15})
			digits += "0123456789abcdef"[half];
	return digits;
}

// Sound that the program encoded itself, and the element that brings it to the form the file wants.
std::optional<MediaTrack> encoded_sound(const RavenMediaStreamAbout &given)
{
	const std::string sound = ",rate=" + std::to_string(given.rate) + ",channels=" + std::to_string(given.channels);
	if (!given.rate || !given.channels)
		return std::nullopt;
	switch (given.format) {
	case RAVEN_MEDIA_AAC: {
		const std::string caps = "audio/mpeg,mpegversion=4,framed=true" + sound;
		const auto configuration = aac_configuration(given);
		if (given.aac_payload == 1)
			return MediaTrack{caps + ",stream-format=adts", "aacparse"};
		return given.aac_payload || !configuration ? std::nullopt :
			std::optional(MediaTrack{caps + ",stream-format=raw,codec_data=(buffer)" + *configuration, "aacparse"});
	}
	case RAVEN_MEDIA_MP3: return MediaTrack{"audio/mpeg,mpegversion=1,layer=3" + sound, "mpegaudioparse"};
	case RAVEN_MEDIA_AC3: return MediaTrack{"audio/x-ac3" + sound, "ac3parse"};
	default: return std::nullopt;
	}
}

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
	if (!given.video && !kept.video && !raw(given.format))
		return given.format == kept.format ? encoded_sound(given) : std::nullopt;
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

// The step between two whole numbers an encoder counts quality in, where the best is the lowest: 100 is close to what comes in, 70 is good.
uint32_t step_of(uint32_t quality) { return 51 - std::min(quality, 100U) * 41 / 100; }

const char *preset_of(uint32_t care) { return care <= 33 ? "veryfast" : care <= 66 ? "faster" : "medium"; }

std::optional<std::string> h264_profile(uint32_t profile)
{
	switch (profile) {
	case 66: case 256: return "constrained-baseline";
	case 0: case 77: return "main";
	case 100: return "high";
	case 257: return "constrained-high";
	default: return std::nullopt;
	}
}

std::optional<std::string> h264_samples(uint32_t bits_per_second, const RavenMediaEncoding &how)
{
	const auto profile = h264_profile(how.profile);
	const bool quality = how.mode == RAVEN_MEDIA_BY_QUALITY;
	const std::string step = std::to_string(step_of(how.quality));
	std::string chain;
	if (gst_has_element("x264enc")) {
		chain = std::string("x264enc speed-preset=") + preset_of(how.care);
		chain += quality ? " pass=qual quantizer=" + step : " bitrate=" + std::to_string(std::max(bits_per_second / 1000, 1U));
		chain += how.between ? " bframes=" + std::to_string(std::min(how.between, 16U)) : "";
		chain += how.distance ? " key-int-max=" + std::to_string(how.distance) : "";
		chain += how.at_once ? " tune=zerolatency" : "";
	} else if (gst_has_element("openh264enc")) {
		// It has no pictures that need a later one.
		chain = "openh264enc" + (quality ? " rate-control=off qp-min=" + step + " qp-max=" + step : " bitrate=" + std::to_string(bits_per_second));
		chain += how.distance ? " gop-size=" + std::to_string(how.distance) : "";
	}
	return chain.empty() || !profile ? std::nullopt : std::optional(chain + " ! video/x-h264,stream-format=byte-stream,alignment=au,profile=" + *profile);
}

std::optional<std::string> h265_samples(uint32_t bits_per_second, const RavenMediaEncoding &how)
{
	// The one profile of eight bits.
	if (how.profile > 1 || !gst_has_element("x265enc"))
		return std::nullopt;
	std::string chain = std::string("x265enc speed-preset=") + preset_of(how.care) + " option-string=\"bframes=" + std::to_string(std::min(how.between, 16U));
	chain += (how.mode == RAVEN_MEDIA_BY_QUALITY ? ":crf=" + std::to_string(step_of(how.quality)) : std::string()) + "\"";
	chain += how.mode == RAVEN_MEDIA_BY_QUALITY ? "" : " bitrate=" + std::to_string(std::max(bits_per_second / 1000, 1U));
	chain += how.distance ? " key-int-max=" + std::to_string(how.distance) : "";
	chain += how.at_once ? " tune=zerolatency" : "";
	return chain + " ! video/x-h265,stream-format=byte-stream,alignment=au";
}

// A stream of encoded pictures without a file around it.
std::optional<MediaTrack> samples_track(const RavenMediaTrack &wanted, const RavenMediaEncoding &how)
{
	const auto &given = wanted.given, &kept = wanted.kept;
	const auto caps = given_caps(given);
	if (!caps || !raw(given.format) || !given.video || !kept.video)
		return std::nullopt;
	const auto encoder = kept.format == RAVEN_MEDIA_H264 ? h264_samples(kept.bits_per_second, how) :
		kept.format == RAVEN_MEDIA_H265 ? h265_samples(kept.bits_per_second, how) : std::nullopt;
	if (!encoder)
		return std::nullopt;
	return MediaTrack{*caps, "videoconvert ! videoscale ! video/x-raw,format=(string){I420,NV12},width=" +
		std::to_string(kept.width ? kept.width : given.width) + ",height=" + std::to_string(kept.height ? kept.height : given.height) + " ! " + *encoder};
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

int64_t units(int64_t nanoseconds) { return nanoseconds < 0 ? -1 : (nanoseconds + 50) / 100; }
int64_t nanoseconds(int64_t units) { return units < 0 || units > INT64_MAX / 100 ? -1 : units * 100; }

}

// The calls of raven_media.h that make a file.
void register_media_maker_service(ApiRegistry &registry, KernelContext &context)
{
	auto &objects = context.objects;
	const auto wake = context.threads.remote_nudge();
	registry.add("RavenMediaMake", 4, [&objects, wake](ApiCall &call) {
		const auto event = objects.object_as<EventObject>(call[3]);
		const auto file = element_of(call.u32(0));
		const uint32_t count = call.u32(2);
		call.ret(0);
		if (!event || !file || !count || count > most_tracks) {
			call.set_last_error(!event ? 6 : file ? 87 : 50);
			return;
		}
		std::vector<MediaTrack> tracks;
		auto movie = std::make_shared<GuestMovie>();
		for (uint32_t index = 0; index < count; ++index) {
			const auto wanted = call.load<RavenMediaTrack>(call[1] + index * sizeof(RavenMediaTrack));
			const auto track = track_of(wanted);
			if (!track) {
				call.set_last_error(50);
				return;
			}
			tracks.push_back(*track);
			movie->given.push_back(wanted.given);
		}
		movie->encoder = MediaEncoder::open(*file, tracks, [event, wake] {
			event->set_state(true);
			wake();
		});
		const auto made = movie->encoder ? objects.add_object(movie) : decltype(objects.add_object(movie)){};
		if (!movie->encoder || made.status)
			call.set_last_error(movie->encoder ? 8 : 50);
		else
			call.ret(made.value);
	});
	registry.add("RavenMediaEncode", 3, [&objects, wake](ApiCall &call) {
		const auto event = objects.object_as<EventObject>(call[2]);
		const auto wanted = call.load<RavenMediaTrack>(call[0]);
		const auto track = samples_track(wanted, call.load<RavenMediaEncoding>(call[1]));
		call.ret(0);
		if (!event || !track) {
			call.set_last_error(event ? 50 : 6);
			return;
		}
		auto movie = std::make_shared<GuestMovie>();
		movie->given.push_back(wanted.given);
		movie->encoder = MediaEncoder::open("identity", {*track}, [event, wake] {
			event->set_state(true);
			wake();
		});
		const auto made = movie->encoder ? objects.add_object(movie) : decltype(objects.add_object(movie)){};
		if (!movie->encoder || made.status)
			call.set_last_error(movie->encoder ? 8 : 50);
		else
			call.ret(made.value);
	});
	// A call on a file, which gets it only for a handle of one.
	const auto add = [&registry, &objects](const char *name, uint32_t words, uint32_t refused, auto handler) {
		registry.add(name, words, [&objects, refused, handler](ApiCall &call) {
			const auto movie = objects.object_as<GuestMovie>(call[0]);
			if (!movie) {
				call.set_last_error(6);
				call.ret(refused);
				return;
			}
			handler(call, *movie);
		});
	};
	add("RavenMediaPut", 4, RAVEN_MEDIA_FAILED, [](ApiCall &call, GuestMovie &movie) {
		const auto about = call.load<RavenMediaSampleAbout>(call[2]);
		if (about.size > largest_sample) {
			call.set_last_error(87);
			call.ret(RAVEN_MEDIA_FAILED);
			return;
		}
		const uint32_t track = call.u32(1);
		MediaSample sample{nanoseconds(about.time), nanoseconds(about.duration), about.key != 0, about.gap != 0,
			about.size ? call.read(call[3], about.size) : std::vector<uint8_t>{}};
		if (track < movie.given.size() && movie.given[track].video)
			picture_for_gstreamer(sample.bytes, movie.given[track].format, movie.given[track].width, movie.given[track].height);
		call.ret(state_code(movie.encoder->write(track, sample)));
	});
	add("RavenMediaEnd", 2, 0, [](ApiCall &call, GuestMovie &movie) {
		movie.encoder->end(call.u32(1));
		call.ret(1);
	});
	add("RavenMediaMade", 4, RAVEN_MEDIA_FAILED, [](ApiCall &call, GuestMovie &movie) {
		if (const auto state = movie.look(); state != MediaEncoder::State::ready) {
			call.ret(state_code(state));
			return;
		}
		const RavenMediaRange range{movie.next->offset, uint32_t(movie.next->bytes.size()), 0};
		call.write(call[1], {reinterpret_cast<const uint8_t *>(&range), sizeof range});
		if (call[2] && call.u32(3) >= range.length) {
			call.write(call[2], movie.next->bytes);
			movie.next.reset();
		}
		call.ret(RAVEN_MEDIA_READY);
	});
	add("RavenMediaEncoded", 4, RAVEN_MEDIA_FAILED, [](ApiCall &call, GuestMovie &movie) {
		if (const auto state = movie.look(); state != MediaEncoder::State::ready) {
			call.ret(state_code(state));
			return;
		}
		const auto &sample = *movie.next;
		const RavenMediaEncodedAbout about{units(sample.time), units(sample.duration), 
			sample.decode_time == INT64_MIN ? INT64_MIN : sample.decode_time / 100, uint32_t(sample.bytes.size()), sample.key};
		call.write(call[1], {reinterpret_cast<const uint8_t *>(&about), sizeof about});
		if (call[2] && call.u32(3) >= about.size) {
			call.write(call[2], sample.bytes);
			movie.next.reset();
		}
		call.ret(RAVEN_MEDIA_READY);
	});
}

}
