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

	static void pad_added(void *, void *pad, Pipeline *self)
	{
		const Gst &api = self->api;
		void *caps = api.pad_caps(pad);
		if (!caps)
			caps = api.pad_query_caps(pad, nullptr);
		const auto stream = caps ? self->describe(caps) : std::nullopt;
		if (caps)
			api.mini_object_unref(caps);
		std::string chain;
		Pad *about = nullptr;
		MediaDrain *drain = nullptr;
		{
			const std::lock_guard guard(self->lock);
			if (stream) {
				const size_t index = self->found.size();
				self->found.push_back(*stream);
				about = &self->pads.emplace_back(Pad{self, index});
				if (index < self->choices.size() && self->choices[index].kind != MediaChoice::skipped)
					chain = chain_of(*stream, self->choices[index]);
			}
			drain = &(stream ? self->drains : self->others).emplace_back(api, !chain.empty(), self->news);
		}
		if (about)
			api.pad_add_probe(pad, Gst::probe_buffer, flowing, about, nullptr);
		if (!(chain.empty() ? self->attach(pad, *drain) : self->attach(pad, *drain, chain)))
			self->broken = true;
	}

	// A single thread reads the file, so each stream has a queue, which holds what the program reads later than another stream. It has no
	// limit of its own, as no more of the file is asked for than the stream the program waits for needs.
	static std::string chain_of(const MediaStream &stream, const MediaChoice &choice)
	{
		std::string chain = "queue name=entry max-size-buffers=0 max-size-bytes=0 max-size-time=0 ! ";
		if (choice.kind == MediaChoice::decoded) {
			if (stream.name != "video/x-raw" && stream.name != "audio/x-raw")
				chain += "decodebin ! ";
			chain += stream.video ? "videoconvert ! videoscale ! " : "audioconvert ! audioresample ! ";
			chain += choice.caps + " ! ";
		} else if (stream.name == "video/x-h264" || stream.name == "video/x-h265") {
			chain += (stream.name == "video/x-h264" ? "h264parse ! " : "h265parse ! ") + stream.name + ",stream-format=byte-stream,alignment=au ! ";
		}
		return chain + "identity name=exit silent=true";
	}

	bool link(void *from, void *element)
	{
		void *const to = api.static_pad(element, "sink");
		const bool linked = to && !api.pad_link(from, to);
		if (to)
			api.object_unref(to);
		return linked;
	}

	// Leads a stream nobody wants out of the pipeline.
	bool attach(void *pad, MediaDrain &drain)
	{
		void *const out = drain.element();
		return out && api.bin_add(pipeline, out) && link(pad, out) && api.sync_state(out);
	}

	bool attach(void *pad, MediaDrain &drain, const std::string &chain)
	{
		// The chain is entered and left at the elements of those names. GStreamer's own choice could be the one after the decoder, which stays
		// without a link until the decoder knows what comes out of it.
		void *const bin = api.parse_bin(chain.c_str(), 0, nullptr), *const out = drain.element();
		if (!bin || !out || !api.bin_add(bin, out))
			return false;
		void *const first = api.bin_get_by_name(bin, "entry"), *const last = api.bin_get_by_name(bin, "exit");
		void *const inner = first ? api.static_pad(first, "sink") : nullptr, *const end = last ? api.static_pad(last, "src") : nullptr;
		void *const entry = inner ? api.ghost_pad("sink", inner) : nullptr;
		const bool whole = entry && end && api.add_pad(bin, entry) && link(end, out);
		for (void *object : {inner, end, first, last})
			if (object)
				api.object_unref(object);
		return whole && api.bin_add(pipeline, bin) && link(pad, bin) && api.sync_state(bin);
	}

	std::optional<MediaStream> describe(void *caps)
	{
		const void *const about = api.caps_size(caps) ? api.caps_structure(caps, 0) : nullptr;
		MediaStream stream;
		if (!about)
			return std::nullopt;
		stream.name = api.structure_name(about);
		stream.video = stream.name.starts_with("video/") || stream.name == "image/jpeg";
		if (!stream.video && !stream.name.starts_with("audio/"))
			return std::nullopt;
		const auto text = [&](const char *member) {
			const char *const value = api.structure_string(about, member);
			return std::string(value ? value : "");
		};
		stream.profile = text("profile");
		stream.sample_format = text("format");
		if (!api.structure_int(about, "mpegversion", &stream.version))
			api.structure_int(about, "wmaversion", &stream.version);
		for (const auto &[member, slot] : std::initializer_list<std::pair<const char *, int *>>{{"layer", &stream.layer}, {"width", &stream.width},
				 {"height", &stream.height}, {"rate", &stream.rate}, {"channels", &stream.channels}, {"depth", &stream.depth},
				 {"block_align", &stream.block}, {"bitrate", &stream.bitrate}})
			api.structure_int(about, member, slot);
		api.structure_fraction(about, "framerate", &stream.rate_numerator, &stream.rate_denominator);
		api.structure_fraction(about, "pixel-aspect-ratio", &stream.aspect_x, &stream.aspect_y);
		const void *const value = api.structure_value(about, "codec_data");
		if (void *const buffer = value ? api.value_buffer(value) : nullptr) {
			stream.codec_data.resize(api.buffer_get_size(buffer));
			api.buffer_extract(buffer, 0, stream.codec_data.data(), stream.codec_data.size());
		}
		return stream;
	}

	const Gst &api;
	const std::function<void()> news;
	const std::vector<MediaChoice> choices;
	const int64_t begins;
	bool arrived = begins <= 0;
	MediaFeed file;
	void *pipeline = nullptr, *bus = nullptr;
	std::mutex lock;
	// Those of the streams, in their order, and of what is neither video nor sound.
	std::deque<MediaDrain> drains, others;
	std::deque<Pad> pads;
	bool all_pads = false, all_read = false;
	std::atomic<bool> broken = false;
};

class GstDecoder final : public MediaDecoder {
public:
	GstDecoder(const Gst &api, uint64_t size, std::function<void()> news) : api(api), size(size), news(std::move(news)) {}

	bool begin()
	{
		run = std::make_unique<Pipeline>(api, size, news, std::vector<MediaChoice>{}, 0);
		return run->run();
	}

	std::optional<Range> wanted() override
	{
		run->settle();
		return run->wanted();
	}

	void feed(uint64_t offset, std::span<const uint8_t> bytes) override { run->feed(offset, bytes); }

	State described() override
	{
		if (known)
			return State::ready;
		if (!run->complete())
			return run->failed() ? State::failed : State::waiting;
		about = run->found;
		length = run->duration();
		known = true;
		return State::ready;
	}

	const std::vector<MediaStream> &streams() const override { return about; }
	int64_t duration() const override { return length; }

	bool start(std::vector<MediaChoice> choices, int64_t time) override
	{
		if (!known)
			return false;
		run = std::make_unique<Pipeline>(api, size, news, std::move(choices), time);
		return run->run();
	}

	State take(size_t stream, MediaSample &sample) override
	{
		if (run->settle())
			return run->take(stream, sample);
		return run->failed() ? State::failed : State::waiting;
	}

private:
	const Gst &api;
	const uint64_t size;
	const std::function<void()> news;
	std::unique_ptr<Pipeline> run;
	std::vector<MediaStream> about;
	int64_t length = -1;
	bool known = false;
};

}

std::unique_ptr<MediaDecoder> MediaDecoder::open(uint64_t size, std::function<void()> news)
{
	const Gst *const api = gstreamer();
	if (!api)
		return nullptr;
	auto decoder = std::make_unique<GstDecoder>(*api, size, std::move(news));
	return decoder->begin() ? std::move(decoder) : nullptr;
}

}
