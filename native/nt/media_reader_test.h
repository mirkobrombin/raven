#pragma once

#include "media_decoder.h"

#include <chrono>
#include <condition_variable>
#include <mutex>

namespace raven {

// Hands a decoder the bytes of a file as it asks for them, as a program does, for the tests of what reads and what makes media files.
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

}
