#include "media_caps.h"
#include "media_reader_test.h"

#include <cstdio>
#include <fstream>
#include <iterator>

// A file with a second of 64x48 video at 10 frames a second and of mono sound, read as a program reads it: bytes on request, the streams it
// has, its samples decoded and as stored, and again from a later time.

namespace {

using raven::MediaChoice;
using raven::MediaDecoder;
using raven::MediaSample;
using raven::Reader;

int fail(const char *what)
{
	std::fprintf(stderr, "%s\n", what);
	return 1;
}

}

// A picture of 12x2: GStreamer keeps the six bytes of a line of colour in eight, Windows in six.
static bool layouts_differ()
{
	std::vector<uint8_t> bytes(24 + 2 * 8);
	for (size_t index = 0; index < bytes.size(); ++index)
		bytes[index] = uint8_t(index);
	const auto made = bytes;
	raven::picture_for_windows(bytes, RAVEN_MEDIA_NV12, 12, 2);
	if (bytes != made)
		return false;
	raven::picture_for_windows(bytes, RAVEN_MEDIA_YV12, 12, 2);
	if (bytes.size() != 24 + 2 * 6 || bytes[23] != 23 || bytes[29] != 29 || bytes[30] != 32 || bytes[35] != 37)
		return false;
	raven::picture_for_gstreamer(bytes, RAVEN_MEDIA_YV12, 12, 2);
	return bytes.size() == made.size() && bytes[29] == 29 && bytes[32] == 32 && bytes[37] == 37;
}

int main(int, char **arguments)
{
	if (!layouts_differ())
		return fail("a picture does not keep its planes in the other layout");
	Reader reader;
	std::ifstream input(arguments[1], std::ios::binary);
	reader.file.assign(std::istreambuf_iterator<char>(input), {});
	reader.decoder = MediaDecoder::open(reader.file.size(), [&reader] { reader.news(); });
	if (!reader.decoder)
		return fail("the decoder does not open");
	auto &decoder = *reader.decoder;
	if (reader.until([&] { return decoder.described(); }) != MediaDecoder::State::ready)
		return fail("the streams are not found");
	const auto streams = decoder.streams();
	if (streams.size() != 2)
		return fail("not two streams");
	const size_t video = streams[0].video ? 0 : 1, sound = 1 - video;
	std::printf("%s %dx%d %d/%d, %s %d Hz %d, %lld ns\n", streams[video].name.c_str(), streams[video].width, streams[video].height,
		streams[video].rate_numerator, streams[video].rate_denominator, streams[sound].name.c_str(), streams[sound].rate, streams[sound].channels,
		static_cast<long long>(decoder.duration()));
	if (streams[video].width != 64 || streams[video].height != 48 || streams[sound].channels != 1 || decoder.duration() < 900'000'000)
		return fail("the streams are described wrongly");
	std::vector<MediaChoice> choices(2);
	const auto count = [&](size_t stream, size_t bytes, int64_t &first) {
		int samples = 0;
		first = -1;
		for (MediaSample sample;; ++samples) {
			const auto state = reader.until([&] { return decoder.take(stream, sample); });
			if (state != MediaDecoder::State::ready) {
				if (state != MediaDecoder::State::ended)
					std::fprintf(stderr, "stopped by %s after %d samples\n", state == MediaDecoder::State::failed ? "an error" : "a wait", samples);
				break;
			}
			if (!samples)
				first = sample.time;
			if (bytes && sample.bytes.size() != bytes) {
				std::fprintf(stderr, "a picture of %zu bytes\n", sample.bytes.size());
				return -1;
			}
		}
		return samples;
	};
	int64_t first = 0;
	choices[video] = {MediaChoice::decoded, "video/x-raw,format=BGRx"};
	choices[sound] = {MediaChoice::decoded, "audio/x-raw,format=S16LE,layout=interleaved,channels=2,rate=48000"};
	if (!decoder.start(choices, 0))
		return fail("the streams do not start");
	const int pictures = count(video, 64 * 48 * 4, first);
	std::printf("%d pictures from %lld ns\n", pictures, static_cast<long long>(first));
	if (pictures != 10 || first != 0)
		return fail("the video is not decoded");
	// The sound was not read meanwhile and is still there, all of it.
	size_t bytes = 0;
	for (MediaSample sample; reader.until([&] { return decoder.take(sound, sample); }) == MediaDecoder::State::ready;)
		bytes += sample.bytes.size();
	if (bytes < 48000 * 4 * 9 / 10)
		return fail("the sound is not decoded");
	choices[sound] = {};
	choices[video] = {MediaChoice::stored, ""};
	const int stored = decoder.start(choices, 0) ? count(video, 0, first) : -1;
	std::printf("%d pictures as stored from %lld ns\n", stored, static_cast<long long>(first));
	if (stored != 10)
		return fail("the video is not delivered as stored");
	choices[video] = {MediaChoice::decoded, "video/x-raw,format=NV12"};
	if (!decoder.start(choices, 0) || count(video, 64 * 48 * 3 / 2, first) != 10)
		return fail("the video is not decoded without the sound");
	const int later = decoder.start(choices, 500'000'000) ? count(video, 64 * 48 * 3 / 2, first) : -1;
	std::printf("%d later pictures from %lld ns\n", later, static_cast<long long>(first));
	if (later < 5 || first > 500'000'000)
		return fail("the video does not start at a later time");
	std::printf("all right\n");
	return 0;
}
