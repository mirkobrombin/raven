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
