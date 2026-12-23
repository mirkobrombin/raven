#include "media_decoder.h"
#include "gstreamer.h"
#include "media_drain.h"
#include "media_feed.h"

#include <algorithm>
#include <atomic>
#include <deque>
#include <mutex>
#include <utility>

namespace raven {

namespace {

// One run of GStreamer over the file: the first finds the streams, each later one delivers those that were chosen. A run from a later time
// goes to it once every stream is there: an earlier seek would be lost on the way through a pipeline that is still being put together.
class Pipeline {
public:
	Pipeline(const Gst &api, uint64_t size, std::function<void()> news, std::vector<MediaChoice> choices, int64_t begins)
		: api(api), news(std::move(news)), choices(std::move(choices)), begins(begins), file(api, size, this->news)
	{
	}

	~Pipeline()
	{
		// Stopping waits for the threads of the pipeline, so no signal arrives afterwards.
		if (pipeline)
			api.set_state(pipeline, Gst::state_null);
		for (void *object : {bus, pipeline})
			if (object)
				api.object_unref(object);
	}

	bool run()
	{
		pipeline = api.pipeline_new(nullptr);
		void *const source = file.element(), *const parser = api.factory_make("parsebin", nullptr);
		if (!pipeline || !source || !parser || !api.bin_add(pipeline, source) || !api.bin_add(pipeline, parser))
			return false;
		bus = api.element_bus(pipeline);
		api.bus_set_sync_handler(bus, told, this, nullptr);
		void *const out = api.static_pad(source, "src"), *const in = api.static_pad(parser, "sink");
		const bool linked = out && in && !api.pad_link(out, in);
		for (void *pad : {out, in})
			if (pad)
				api.object_unref(pad);
		if (!linked)
			return false;
		connect(parser, "pad-added", reinterpret_cast<void (*)()>(pad_added));
		connect(parser, "drained", reinterpret_cast<void (*)()>(drained));
		return api.set_state(pipeline, Gst::state_playing) != 0;
	}

	// Brings a run from a later time there once every stream delivers; whether samples can be taken.
	bool settle()
	{
		if (arrived)
			return true;
		MediaDrain *asked = nullptr;
		{
			const std::lock_guard guard(lock);
			const auto delivers = [](MediaDrain &drain) { return !drain.keeping() || drain.prepared(); };
			if ((drains.size() < choices.size() && !all_read) || !std::ranges::all_of(drains, delivers))
				return false;
			const auto chosen = std::ranges::find_if(drains, &MediaDrain::keeping);
			asked = chosen != drains.end() ? &*chosen : nullptr;
		}
		// One stream asks for all of them.
		if (asked && !asked->seek(begins))
			broken = true;
		arrived = true;
		return true;
	}

	std::optional<MediaDecoder::Range> wanted() { return file.wanted(); }
	void feed(uint64_t offset, std::span<const uint8_t> bytes) { file.feed(offset, bytes); }

	// Every stream is known: data came on each, or there is no more of it.
	bool complete()
	{
		const std::lock_guard guard(lock);
		return all_read || (all_pads && std::ranges::all_of(pads, &Pad::flows));
	}

	bool failed() const { return broken; }

	int64_t duration()
	{
		// GStreamer answers with locks its own threads hold when they come here with news of a stream.
		std::vector<MediaDrain *> asked;
		{
			const std::lock_guard guard(lock);
			for (auto &drain : drains)
				asked.push_back(&drain);
		}
		int64_t longest = -1;
		for (auto *const drain : asked)
			longest = std::max(longest, drain->duration());
		return longest;
	}

	MediaDecoder::State take(size_t stream, MediaSample &out)
	{
		auto state = MediaDecoder::State::waiting;
		{
			const std::lock_guard guard(lock);
			if (stream < drains.size())
				state = drains[stream].take(out);
			else if (all_read)
				state = MediaDecoder::State::ended;
		}
		return state == MediaDecoder::State::waiting && failed() ? MediaDecoder::State::failed : state;
	}

	std::vector<MediaStream> found;

private:
	void connect(void *object, const char *signal, void (*handler)()) { api.signal_connect(object, signal, handler, this, nullptr, 0); }

	// Called for each message on the thread that sends it, which hands the message over.
	static int told(void *, void *message, void *data)
	{
		auto *const self = static_cast<Pipeline *>(data);
		const bool error = gst_message_kind(message) == Gst::message_error;
		self->api.mini_object_unref(message);
		if (error) {
			self->broken = true;
			self->news();
		}
		return 0;
	}

	// A pad of the parser and what is known of its stream.
	struct Pad {
		Pipeline *owner;
		size_t index;
		bool flows = false;
	};

	// The parser holds its pads back until it has added all of them, so the first data to pass one says that no more will come. Its caps
	// are whole only then, as some parsers learn them from the data.
	static int flowing(void *pad, void *, void *data)
	{
		auto *const about = static_cast<Pad *>(data);
		Pipeline *const self = about->owner;
		void *const caps = self->api.pad_caps(pad);
		const auto stream = caps ? self->describe(caps) : std::nullopt;
		if (caps)
			self->api.mini_object_unref(caps);
		{
			const std::lock_guard guard(self->lock);
			if (stream)
				self->found[about->index] = *stream;
			about->flows = true;
			self->all_pads = true;
		}
		self->news();
		return Gst::probe_remove;
	}

	static void drained(void *, Pipeline *self)
	{
		{
			const std::lock_guard guard(self->lock);
			self->all_pads = self->all_read = true;
		}
		self->news();
	}
