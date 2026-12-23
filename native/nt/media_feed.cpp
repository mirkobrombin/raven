#include "media_feed.h"
#include "gstreamer.h"

#include <algorithm>

namespace raven {

namespace {

constexpr uint32_t largest_read = 256 * 1024;

MediaFeed *owner(void *pad) { return static_cast<MediaFeed *>(gstreamer()->pad_private(pad)); }

}

void *MediaFeed::element()
{
	void *const bin = api.bin_new(nullptr), *const pad = bin ? api.pad_new("src", Gst::pad_source) : nullptr;
	if (!pad)
		return nullptr;
	api.pad_set_private(pad, this);
	api.pad_set_getrange(pad, read_range, nullptr, nullptr);
	api.pad_set_activatemode(pad, activated, nullptr, nullptr);
	api.pad_set_event(pad, event_sent, nullptr, nullptr);
	api.pad_set_query(pad, asked, nullptr, nullptr);
	return api.add_pad(bin, pad) ? bin : nullptr;
}

std::optional<MediaDecoder::Range> MediaFeed::wanted()
{
	const std::lock_guard guard(lock);
	if (!request || request->answered())
		return std::nullopt;
	const uint32_t there = uint32_t(request->bytes.size());
	return MediaDecoder::Range{request->offset + there, std::min(request->length - there, largest_read)};
}

void MediaFeed::feed(uint64_t offset, std::span<const uint8_t> bytes)
{
	bool more = false;
	{
		const std::lock_guard guard(lock);
		if (!request || request->answered() || offset != request->offset + request->bytes.size())
			return;
		const auto taken = bytes.first(std::min<size_t>(bytes.size(), request->length - request->bytes.size()));
		request->bytes.insert(request->bytes.end(), taken.begin(), taken.end());
		request->ended = bytes.empty();
		more = !request->answered();
	}
	if (more)
		news();
	else
		changed.notify_all();
}

// Only one read runs at a time, as GStreamer holds the pad's stream lock around it.
int MediaFeed::read(uint64_t offset, uint32_t length, void **buffer)
{
	if (offset >= size)
		return Gst::flow_end;
	Request answer;
	{
		const std::lock_guard guard(lock);
		if (!open)
			return Gst::flow_flushing;
		request.emplace(Request{offset, uint32_t(std::min<uint64_t>(length, size - offset)), {}});
	}
	news();
	{
		std::unique_lock guard(lock);
		changed.wait(guard, [this] { return !request || request->answered(); });
		if (!request)
			return Gst::flow_flushing;
		answer = std::move(*request);
		request.reset();
	}
	if (answer.bytes.empty())
		return Gst::flow_end;
	void *const filled = *buffer ? *buffer : api.buffer_new_allocate(nullptr, answer.bytes.size(), nullptr);
	if (!filled || api.buffer_fill(filled, 0, answer.bytes.data(), answer.bytes.size()) != answer.bytes.size())
		return Gst::flow_error;
	api.buffer_set_size(filled, int64_t(answer.bytes.size()));
	// A demuxer that keeps what it has read looks for it by this offset.
	gst_buffer_place(filled, offset, answer.bytes.size());
	*buffer = filled;
	return Gst::flow_ok;
}

void MediaFeed::allow(bool reading)
{
	{
		const std::lock_guard guard(lock);
		open = reading;
		if (!reading)
			request.reset();
	}
	changed.notify_all();
}

int MediaFeed::read_range(void *pad, void *, uint64_t offset, unsigned length, void **buffer)
{
	return owner(pad)->read(offset, length, buffer);
}

// The pad is made ready for pushing first, which it accepts and never does, and then for reading once the demuxer asks for that.
int MediaFeed::activated(void *pad, void *, int, int active)
{
	owner(pad)->allow(active);
	return 1;
}

int MediaFeed::event_sent(void *pad, void *, void *event)
{
	MediaFeed *const self = owner(pad);
	const int kind = gst_event_kind(event);
	self->api.mini_object_unref(event);
	if (kind != Gst::event_flush_start && kind != Gst::event_flush_stop)
		return 0;
	self->allow(kind == Gst::event_flush_stop);
	return 1;
}

int MediaFeed::asked(void *pad, void *parent, void *query)
{
	MediaFeed *const self = owner(pad);
	const Gst &api = self->api;
	int format = 0;
	switch (gst_query_kind(query)) {
	case Gst::query_duration_kind:
		api.query_parse_duration(query, &format, nullptr);
		if (format != Gst::format_bytes)
			return 0;
		api.query_set_duration(query, format, int64_t(self->size));
		return 1;
	case Gst::query_seeking:
		api.query_parse_seeking(query, &format, nullptr, nullptr, nullptr);
		if (format != Gst::format_bytes)
			return 0;
		api.query_set_seeking(query, format, 1, 0, int64_t(self->size));
		return 1;
	case Gst::query_scheduling:
		api.query_set_scheduling(query, Gst::scheduling_seekable, 1, -1, 0);
		api.query_add_scheduling_mode(query, Gst::pad_mode_pull);
		return 1;
	default:
		return api.pad_query_default(pad, parent, query);
	}
}

}
