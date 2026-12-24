#include "media_encoder.h"
#include "gstreamer.h"
#include "media_spill.h"

#include <atomic>
#include <utility>

namespace raven {

namespace {

// How much may wait before an encoder. What comes out of it is small and waits without a limit for the other streams, so a program that
// hands over one stream far ahead of another is never held up for good.
constexpr uint64_t most_waiting = 32 << 20;

class GstEncoder final : public MediaEncoder {
public:
	GstEncoder(const Gst &api, std::function<void()> news) : api(api), news(std::move(news)), spill(api, this->news) {}

	~GstEncoder() override
	{
		// Stopping waits for the threads of the pipeline, so nothing arrives afterwards.
		if (pipeline)
			api.set_state(pipeline, Gst::state_null);
		for (void *const source : sources)
			if (source)
				api.object_unref(source);
		for (void *object : {bus, pipeline})
			if (object)
				api.object_unref(object);
	}

	bool begin(const std::string &file, const std::vector<MediaTrack> &tracks)
	{
		std::string description = file + " name=file";
		for (size_t index = 0; index < tracks.size(); ++index)
			description += "  appsrc name=in" + std::to_string(index) + " format=time max-bytes=0 caps=\"" + tracks[index].caps + "\" ! " +
				tracks[index].chain + " ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=0 ! file.";
		// What the host lacks an element for comes back in parts, with an error.
		void *error = nullptr;
		pipeline = api.parse_launch(description.c_str(), &error);
		if (error)
			api.error_free(error);
		if (!pipeline || error)
			return false;
		bus = api.element_bus(pipeline);
		api.bus_set_sync_handler(bus, told, this, nullptr);
		for (size_t index = 0; index < tracks.size(); ++index)
			if (!sources.emplace_back(api.bin_get_by_name(pipeline, ("in" + std::to_string(index)).c_str())))
				return false;
		return join() && api.set_state(pipeline, Gst::state_playing) != 0 && !broken;
	}

	State write(size_t track, const MediaSample &sample) override
	{
		if (broken || track >= sources.size())
			return State::failed;
		if (api.app_src_level(sources[track]) >= most_waiting)
			return State::waiting;
		void *const buffer = api.buffer_new_allocate(nullptr, sample.bytes.size(), nullptr);
		if (!buffer)
			return State::failed;
		api.buffer_fill(buffer, 0, sample.bytes.data(), sample.bytes.size());
		gst_buffer_set_times(buffer, sample.time < 0 ? Gst::no_time : uint64_t(sample.time), sample.duration < 0 ? Gst::no_time : uint64_t(sample.duration));
		return api.app_src_push_buffer(sources[track], buffer) == Gst::flow_ok ? State::ready : State::failed;
	}

	void end(size_t track) override
	{
		if (track < sources.size())
			api.app_src_end_of_stream(sources[track]);
	}

	State take(Piece &piece) override
	{
		const State state = spill.take(piece);
		return state == State::waiting && broken ? State::failed : state;
	}

	// Has the encoders tell when they have taken a sample, which makes room for another.
	void follow()
	{
		for (void *const source : sources)
			if (void *const pad = api.static_pad(source, "src")) {
				api.pad_add_probe(pad, Gst::probe_buffer, taken, this, nullptr);
				api.object_unref(pad);
			}
	}

private:
	bool join()
	{
		follow();
		void *const file = api.bin_get_by_name(pipeline, "file"), *const end = spill.element();
		void *const out = file ? api.static_pad(file, "src") : nullptr, *const in = end ? api.static_pad(end, "sink") : nullptr;
		const bool linked = out && in && api.bin_add(pipeline, end) && !api.pad_link(out, in);
		for (void *object : {file, out, in})
			if (object)
				api.object_unref(object);
		return linked;
	}

	static int taken(void *, void *, void *data)
	{
		static_cast<GstEncoder *>(data)->news();
		return Gst::probe_ok;
	}

	// Called for each message on the thread that sends it, which hands the message over.
	static int told(void *, void *message, void *data)
	{
		auto *const self = static_cast<GstEncoder *>(data);
		const bool error = gst_message_kind(message) == Gst::message_error;
		self->api.mini_object_unref(message);
		if (error) {
			self->broken = true;
			self->news();
		}
		return 0;
	}

	const Gst &api;
	const std::function<void()> news;
	MediaSpill spill;
	void *pipeline = nullptr, *bus = nullptr;
	std::vector<void *> sources;
	std::atomic<bool> broken = false;
};

}

std::unique_ptr<MediaEncoder> MediaEncoder::open(const std::string &file, const std::vector<MediaTrack> &tracks, std::function<void()> news)
{
	const Gst *const api = gstreamer();
	if (!api || tracks.empty())
		return nullptr;
	auto encoder = std::make_unique<GstEncoder>(*api, std::move(news));
	return encoder->begin(file, tracks) ? std::move(encoder) : nullptr;
}

}
