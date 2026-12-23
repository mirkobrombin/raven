#pragma once

#include "media_decoder.h"

#include <condition_variable>
#include <mutex>

namespace raven {

struct Gst;

// The place in a pipeline where a file comes in: an element with one pad, from which the demuxer reads the bytes of a range. A read waits
// until the caller has handed those bytes over, and a flush ends it, so what was read for one place never passes for data of another.
class MediaFeed {
public:
	// `news` is called when wanted() may answer something else than before. The pipeline must have stopped before the feed goes away.
	MediaFeed(const Gst &api, uint64_t size, const std::function<void()> &news) : api(api), size(size), news(news) {}

	// Makes the element, which belongs to the bin it is added to; null when GStreamer does not. Its pad is named "src".
	void *element();
	std::optional<MediaDecoder::Range> wanted();
	void feed(uint64_t offset, std::span<const uint8_t> bytes);

private:
	struct Request {
		uint64_t offset;
		uint32_t length;
		std::vector<uint8_t> bytes;
		bool ended = false;

		bool answered() const { return ended || bytes.size() == length; }
	};

	int read(uint64_t offset, uint32_t length, void **buffer);
	void allow(bool reading);

	static int read_range(void *pad, void *parent, uint64_t offset, unsigned length, void **buffer);
	static int activated(void *pad, void *parent, int mode, int active);
	static int event_sent(void *pad, void *parent, void *event);
	static int asked(void *pad, void *parent, void *query);

	const Gst &api;
	const uint64_t size;
	const std::function<void()> &news;
	std::mutex lock;
	std::condition_variable changed;
	bool open = false;
	std::optional<Request> request;
};

}
