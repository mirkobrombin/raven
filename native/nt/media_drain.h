#pragma once

#include "media_decoder.h"

#include <condition_variable>
#include <deque>
#include <mutex>

namespace raven {

struct Gst;

// The place in a pipeline where a stream comes out: an element with one pad, which keeps a few samples and has the stream wait while nobody
// takes them. GStreamer's own sinks wait with the lock that a change of the pipeline's state needs, and hold the other streams up with
// it. This one has no state besides its samples: it needs neither a clock nor to be prepared before the pipeline plays.
class MediaDrain {
public:
	// `news` is called when take() may answer something else than before. One that does not keep its samples lets them all go by. The
	// pipeline must have stopped before the drain goes away.
	MediaDrain(const Gst &api, bool keeps, const std::function<void()> &news) : api(api), keeps(keeps), news(news) {}
	~MediaDrain();

	// Makes the element, which belongs to the bin it is added to; null when GStreamer does not. Its pad is named "sink".
	void *element();
	bool keeping() const { return keeps; }
	// Whether take() has an answer.
	bool prepared();
	MediaDecoder::State take(MediaSample &out);
	// Asks the pipeline to go on from the key frame before a time. The samples kept until then are gone when it returns.
	bool seek(int64_t time);
	// The length of the stream; -1 when it is not known.
	int64_t duration();

private:
	int put(void *buffer);
	void allow(bool running);
	void receive(void *event, int kind);
	std::optional<MediaSample> read(void *buffer);

	static int arrived(void *pad, void *parent, void *buffer);
	static int activated(void *pad, void *parent, int mode, int active);
	static int event_sent(void *pad, void *parent, void *event);

	const Gst &api;
	const bool keeps;
	const std::function<void()> &news;
	void *pad = nullptr;
	std::mutex lock;
	std::condition_variable changed;
	std::deque<MediaSample> samples;
	// The event that places the times of the samples in the stream. Only the thread of the stream uses it.
	void *segment = nullptr;
	bool open = false, ended = false;
};

}
