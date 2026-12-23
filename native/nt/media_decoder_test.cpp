#include "media_decoder.h"

#include <condition_variable>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <mutex>

// A file with a second of 64x48 video at 10 frames a second and of mono sound, read as a program reads it: bytes on request, the streams it
// has, its samples decoded and as stored, and again from a later time.

namespace {

using raven::MediaChoice;
using raven::MediaDecoder;
using raven::MediaSample;

struct Reader {
	std::vector<uint8_t> file;
	std::mutex lock;
	std::condition_variable arrived;
	uint64_t count = 0, seen = 0;
	std::unique_ptr<MediaDecoder> decoder;

	void news()
	{
		{
			const std::lock_guard guard(lock);
			++count;
		}
		arrived.notify_all();
	}

	template <typename Question> MediaDecoder::State until(Question question)
	{
		for (;;) {
			const auto state = question();
			if (state != MediaDecoder::State::waiting)
				return state;
			if (const auto range = decoder->wanted()) {
				decoder->feed(range->offset, std::span(file).subspan(range->offset, range->length));
				continue;
			}
			std::unique_lock guard(lock);
			if (!arrived.wait_for(guard, std::chrono::seconds(10), [&] { return count != seen; }))
				return MediaDecoder::State::waiting;
			seen = count;
		}
	}
};

int fail(const char *what)
{
	std::fprintf(stderr, "%s\n", what);
	return 1;
}

}
