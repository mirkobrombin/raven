#include "media_spill.h"
#include "gstreamer.h"

#include <utility>

namespace raven {

namespace {

constexpr uint32_t needs_others = 1 << 13;

int64_t since(uint64_t time, uint64_t origin, int64_t unknown) { return time == Gst::no_time ? unknown : int64_t(time - origin); }

MediaSpill *owner(void *pad) { return static_cast<MediaSpill *>(gstreamer()->pad_private(pad)); }

}

void *MediaSpill::element()
{
	void *const bin = api.bin_new(nullptr), *const pad = bin ? api.pad_new("sink", Gst::pad_sink) : nullptr;
	if (!pad)
		return nullptr;
	api.pad_set_private(pad, this);
	api.pad_set_chain(pad, arrived, nullptr, nullptr);
	api.pad_set_event(pad, event_sent, nullptr, nullptr);
	api.pad_set_query(pad, asked, nullptr, nullptr);
	return api.add_pad(bin, pad) ? bin : nullptr;
}

MediaEncoder::State MediaSpill::take(MediaEncoder::Piece &piece)
{
	const std::lock_guard guard(lock);
	if (pieces.empty())
		return ended ? MediaEncoder::State::ended : MediaEncoder::State::waiting;
	piece = std::move(pieces.front());
	pieces.pop_front();
	return MediaEncoder::State::ready;
}

void MediaSpill::put(void *buffer)
{
	MediaEncoder::Piece piece{place, std::vector<uint8_t>(api.buffer_get_size(buffer))};
	if (piece.bytes.empty())
		return;
	api.buffer_extract(buffer, 0, piece.bytes.data(), piece.bytes.size());
	place += piece.bytes.size();
	piece.time = since(gst_buffer_time(buffer), origin, -1);
	piece.duration = since(gst_buffer_duration(buffer), 0, -1);
	piece.decode_time = since(gst_buffer_decode_time(buffer), origin, INT64_MIN);
	piece.key = !(gst_buffer_flags(buffer) & needs_others);
	{
		const std::lock_guard guard(lock);
		pieces.push_back(std::move(piece));
	}
	news();
}

void MediaSpill::receive(void *event)
{
	const int kind = gst_event_kind(event);
	if (kind == Gst::event_segment) {
		const void *segment = nullptr;
		api.event_parse_segment(event, &segment);
		// What makes the file goes back, or on again, with a segment in bytes; one in time starts the file.
		const bool bytes = gst_segment_format(segment) == Gst::format_bytes;
		place = bytes ? gst_segment_start(segment) : 0;
		origin = bytes ? 0 : gst_segment_start(segment);
	} else if (kind == Gst::event_end) {
		{
			const std::lock_guard guard(lock);
			ended = true;
		}
		news();
	}
}

int MediaSpill::arrived(void *pad, void *, void *buffer)
{
	MediaSpill *const self = owner(pad);
	self->put(buffer);
	self->api.mini_object_unref(buffer);
	return Gst::flow_ok;
}

int MediaSpill::event_sent(void *pad, void *, void *event)
{
	MediaSpill *const self = owner(pad);
	self->receive(event);
	self->api.mini_object_unref(event);
	return 1;
}

int MediaSpill::asked(void *pad, void *parent, void *query)
{
	const Gst &api = owner(pad)->api;
	int format = 0;
	if (gst_query_kind(query) != Gst::query_seeking)
		return api.pad_query_default(pad, parent, query);
	api.query_parse_seeking(query, &format, nullptr, nullptr, nullptr);
	if (format != Gst::format_bytes)
		return 0;
	api.query_set_seeking(query, format, 1, 0, -1);
	return 1;
}

}
