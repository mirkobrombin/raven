#include "media_encoder.h"
#include "media_reader_test.h"

#include <cstdio>
#include <cstring>

// Files made from pictures and sound: the bytes are put together as they come, some of them where others were before, and the file is
// read again. The elements are those of GStreamer's own plugin sets, which every host that plays media has.

namespace {

using raven::MediaChoice;
using raven::MediaDecoder;
using raven::MediaEncoder;
using raven::MediaSample;
using raven::MediaTrack;
using raven::Reader;

constexpr int64_t second = 1'000'000'000;
constexpr size_t picture = 64 * 48 * 4;

int fail(const char *what)
{
	std::fprintf(stderr, "%s\n", what);
	return 1;
}

struct Writer {
	std::vector<uint8_t> file;
	std::mutex lock;
	std::condition_variable arrived;
	uint64_t count = 0, seen = 0;
	bool went_back = false;
	std::unique_ptr<MediaEncoder> encoder;

	bool open(const char *kind, const std::vector<MediaTrack> &tracks)
	{
		encoder = MediaEncoder::open(kind, tracks, [this] {
			{
				const std::lock_guard guard(lock);
				++count;
			}
			arrived.notify_all();
		});
		return encoder != nullptr;
	}

	// Reads what is there of the file; whether there may be more.
	MediaEncoder::State drain()
	{
		for (MediaEncoder::Piece piece;;) {
			const auto state = encoder->take(piece);
			if (state != MediaEncoder::State::ready)
				return state;
			went_back |= piece.offset < file.size();
			file.resize(std::max<size_t>(file.size(), piece.offset + piece.bytes.size()));
			std::memcpy(file.data() + piece.offset, piece.bytes.data(), piece.bytes.size());
		}
	}

	bool finish()
	{
		for (;;) {
			const auto state = drain();
			if (state != MediaEncoder::State::waiting)
				return state == MediaEncoder::State::ended;
			std::unique_lock guard(lock);
			if (!arrived.wait_for(guard, std::chrono::seconds(10), [&] { return count != seen; }))
				return false;
			seen = count;
		}
	}
};

// The samples of a stream of the file, decoded; -1 when it does not read to its end.
int samples_of(const std::vector<uint8_t> &file, bool video, const char *caps, size_t &bytes)
{
	Reader reader;
	reader.file = file;
	reader.decoder = MediaDecoder::open(file.size(), [&reader] { reader.news(); });
	if (!reader.decoder || reader.until([&] { return reader.decoder->described(); }) != MediaDecoder::State::ready)
		return -1;
	const auto streams = reader.decoder->streams();
	std::vector<MediaChoice> choices(streams.size());
	size_t chosen = 0;
	while (chosen < streams.size() && streams[chosen].video != video)
		++chosen;
	if (chosen == streams.size())
		return -1;
	choices[chosen] = {MediaChoice::decoded, caps};
	if (!reader.decoder->start(choices, 0))
		return -1;
	int samples = 0;
	bytes = 0;
	for (MediaSample sample;; ++samples) {
		const auto state = reader.until([&] { return reader.decoder->take(chosen, sample); });
		if (state != MediaDecoder::State::ready)
			return state == MediaDecoder::State::ended ? samples : -1;
		bytes += sample.bytes.size();
	}
}

}

int main()
{
	const MediaTrack pictures{"video/x-raw,format=BGRx,width=64,height=48,framerate=10/1", "videoconvert ! jpegenc"};
	const MediaTrack sound{"audio/x-raw,format=S16LE,layout=interleaved,rate=48000,channels=1", "audioconvert ! audio/x-raw,format=S16LE"};
	Writer without_encoder, without_file;
	if (without_encoder.open("avimux", {{pictures.caps, "no_such_encoder"}}) || without_file.open("no_such_file", {pictures}))
		return fail("an encoder the host does not have opens");

	Writer film;
	if (!film.open("avimux", {pictures, sound}))
		return fail("the encoder does not open");
	// All of the video comes before any of the sound, which must not hold it up.
	for (int index = 0; index < 10; ++index)
		if (film.encoder->write(0, {index * second / 10, second / 10, true, false, std::vector<uint8_t>(picture, uint8_t(index * 20))}) != MediaEncoder::State::ready)
			return fail("a picture is not taken");
	film.encoder->end(0);
	for (int index = 0; index < 10; ++index)
		if (film.encoder->write(1, {index * second / 10, second / 10, true, false, std::vector<uint8_t>(4800 * 2)}) != MediaEncoder::State::ready)
			return fail("the sound is not taken");
	film.encoder->end(1);
	if (!film.finish())
		return fail("the file does not end");
	size_t bytes = 0;
	const int shown = samples_of(film.file, true, "video/x-raw,format=BGRx", bytes);
	std::printf("%zu bytes, %d pictures\n", film.file.size(), shown);
	if (shown != 10 || bytes != 10 * picture)
		return fail("the pictures are not in the file");
	if (!film.went_back)
		return fail("the header of the file was not filled in");
	if (samples_of(film.file, false, "audio/x-raw,format=S16LE,layout=interleaved", bytes) <= 0 || bytes != 48000 * 2)
		return fail("the sound is not in the file");

	Writer wave;
	if (!wave.open("wavenc", {sound}) || wave.encoder->write(0, {0, second, true, false, std::vector<uint8_t>(48000 * 2, 1)}) != MediaEncoder::State::ready)
		return fail("the sound file does not open");
	wave.encoder->end(0);
	if (!wave.finish() || wave.file.size() < 44 + 48000 * 2 || std::memcmp(wave.file.data(), "RIFF", 4))
		return fail("the sound file is not made");
	uint32_t length = 0;
	std::memcpy(&length, wave.file.data() + 4, 4);
	if (length + 8 != wave.file.size())
		return fail("the sound file does not say its length");
	std::printf("all right\n");
	return 0;
}
