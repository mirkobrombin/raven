#pragma once

#include "media_encoder.h"

#include <deque>
#include <mutex>

namespace raven {

struct Gst;

// The place in a pipeline where a file that is being made comes out: an element with one pad, which keeps the bytes with their places
// until they are taken. It tells what makes the file that it may go back, which the program's own file has to follow.
class MediaSpill {
public:
	// The pipeline must have stopped before the spill goes away.
	MediaSpill(const Gst &api, const std::function<void()> &news) : api(api), news(news) {}

	// Makes the element, which belongs to the bin it is added to; null when GStreamer does not. Its pad is named "sink".
	void *element();
	MediaEncoder::State take(MediaEncoder::Piece &piece);

private:
	void put(void *buffer);
	void receive(void *event);

	static int arrived(void *pad, void *parent, void *buffer);
	static int event_sent(void *pad, void *parent, void *event);
	static int asked(void *pad, void *parent, void *query);

	const Gst &api;
	const std::function<void()> &news;
	std::mutex lock;
	std::deque<MediaEncoder::Piece> pieces;
	// Where the next bytes go. Only the thread of the stream uses it.
	uint64_t place = 0;
	// Where the stream begins in the times of its samples. Some encoders begin far from zero, to have room for times before the first.
	uint64_t origin = 0;
	bool ended = false;
};

}
