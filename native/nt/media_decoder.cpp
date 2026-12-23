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
