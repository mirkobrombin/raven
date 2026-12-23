#include "media_drain.h"
#include "gstreamer.h"

#include <utility>

namespace raven {

namespace {

constexpr size_t most_samples = 4;

MediaDrain *owner(void *pad) { return static_cast<MediaDrain *>(gstreamer()->pad_private(pad)); }

}

MediaDrain::~MediaDrain()
{
	if (segment)
		api.mini_object_unref(segment);
}

void *MediaDrain::element()
{
	void *const bin = api.bin_new(nullptr);
	pad = bin ? api.pad_new("sink", Gst::pad_sink) : nullptr;
	if (!pad)
		return nullptr;
	api.pad_set_private(pad, this);
	api.pad_set_chain(pad, arrived, nullptr, nullptr);
	api.pad_set_activatemode(pad, activated, nullptr, nullptr);
	api.pad_set_event(pad, event_sent, nullptr, nullptr);
	return api.add_pad(bin, pad) ? bin : nullptr;
}

bool MediaDrain::prepared()
{
	const std::lock_guard guard(lock);
	return ended || !samples.empty();
}

MediaDecoder::State MediaDrain::take(MediaSample &out)
{
	{
		const std::lock_guard guard(lock);
		if (samples.empty())
			return ended ? MediaDecoder::State::ended : MediaDecoder::State::waiting;
		out = std::move(samples.front());
		samples.pop_front();
	}
	changed.notify_all();
	return MediaDecoder::State::ready;
}

bool MediaDrain::seek(int64_t time)
{
	constexpr int flush = 1, key_unit = 4, snap_before = 32, from_time = 1, no_end = 0;
	return api.pad_push_event(pad, api.event_new_seek(1.0, Gst::format_time, flush | key_unit | snap_before, from_time, time, no_end, -1));
}

int64_t MediaDrain::duration()
{
	int64_t length = -1;
	return api.pad_peer_query_duration(pad, Gst::format_time, &length) ? length : -1;
}

// Whether the buffer is a sample: the headers some formats send ahead, without a time, are part of the stream's description.
std::optional<MediaSample> MediaDrain::read(void *buffer)
{
	constexpr uint32_t discontinuity = 1 << 6, header = 1 << 10, needs_others = 1 << 13;
	const uint32_t flags = gst_buffer_flags(buffer);
	const uint64_t time = gst_buffer_time(buffer), length = gst_buffer_duration(buffer);
	if (flags & header && time == Gst::no_time)
		return std::nullopt;
	const void *within = nullptr;
	if (segment)
		api.event_parse_segment(segment, &within);
	const uint64_t placed = time == Gst::no_time || !within ? time : api.segment_to_stream_time(within, Gst::format_time, time);
	MediaSample sample;
	sample.time = placed == Gst::no_time ? -1 : int64_t(placed);
	sample.duration = length == Gst::no_time ? -1 : int64_t(length);
	sample.key = !(flags & needs_others);
	sample.gap = flags & discontinuity;
	sample.bytes.resize(api.buffer_get_size(buffer));
	api.buffer_extract(buffer, 0, sample.bytes.data(), sample.bytes.size());
	return sample;
}

int MediaDrain::put(void *buffer)
{
	auto sample = keeps ? read(buffer) : std::nullopt;
	{
		std::unique_lock guard(lock);
		if (sample)
			changed.wait(guard, [this] { return !open || samples.size() < most_samples; });
		if (!open)
			return Gst::flow_flushing;
		if (!sample)
			return Gst::flow_ok;
		samples.push_back(std::move(*sample));
	}
	news();
	return Gst::flow_ok;
}

void MediaDrain::allow(bool running)
{
	{
		const std::lock_guard guard(lock);
		open = running;
		samples.clear();
		ended = false;
	}
	changed.notify_all();
}

void MediaDrain::receive(void *event, int kind)
{
	if (kind == Gst::event_flush_start || kind == Gst::event_flush_stop) {
		allow(kind == Gst::event_flush_stop);
	} else if (kind == Gst::event_segment) {
		std::swap(segment, event);
	} else if (kind == Gst::event_end) {
		{
			const std::lock_guard guard(lock);
			ended = true;
		}
		news();
	}
	if (event)
		api.mini_object_unref(event);
}

int MediaDrain::arrived(void *pad, void *, void *buffer)
{
	MediaDrain *const self = owner(pad);
	const int result = self->put(buffer);
	self->api.mini_object_unref(buffer);
	return result;
}

int MediaDrain::activated(void *pad, void *, int, int active)
{
	owner(pad)->allow(active);
	return 1;
}

int MediaDrain::event_sent(void *pad, void *, void *event)
{
	owner(pad)->receive(event, gst_event_kind(event));
	return 1;
}

}
