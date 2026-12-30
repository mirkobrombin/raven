#pragma once

#include <cstddef>
#include <cstdint>

namespace raven {

// The GStreamer calls the runtime makes, loaded at the first use: the runtime does not link GStreamer, and works without it.
struct Gst {
	int (*init_check)(int *, char ***, void **);
	void *(*parse_launch)(const char *, void **);
	void *(*parse_bin)(const char *, int, void **);
	void *(*bin_get_by_name)(void *, const char *);
	void *(*pipeline_new)(const char *);
	void *(*bin_new)(const char *);
	int (*bin_add)(void *, void *);
	int (*set_state)(void *, int);
	int (*sync_state)(void *);
	void *(*static_pad)(void *, const char *);
	void *(*ghost_pad)(const char *, void *);
	int (*add_pad)(void *, void *);
	void *(*element_bus)(void *);
	int (*pad_peer_query_duration)(void *, int, int64_t *);
	void *(*event_new_seek)(double, int, int, int, int64_t, int, int64_t);
	void (*event_parse_segment)(void *, const void **);
	int (*pad_push_event)(void *, void *);
	void (*object_unref)(void *);
	void (*error_free)(void *);
	void *(*factory_find)(const char *);
	void *(*factory_make)(const char *, const char *);
	void *(*pad_new)(const char *, int);
	void (*pad_set_private)(void *, void *);
	void *(*pad_private)(void *);
	void (*pad_set_getrange)(void *, int (*)(void *, void *, uint64_t, unsigned, void **), void *, void (*)(void *));
	void (*pad_set_activatemode)(void *, int (*)(void *, void *, int, int), void *, void (*)(void *));
	void (*pad_set_chain)(void *, int (*)(void *, void *, void *), void *, void (*)(void *));
	void (*pad_set_event)(void *, int (*)(void *, void *, void *), void *, void (*)(void *));
	void (*pad_set_query)(void *, int (*)(void *, void *, void *), void *, void (*)(void *));
	int (*pad_query_default)(void *, void *, void *);
	void (*query_parse_duration)(void *, int *, int64_t *);
	void (*query_set_duration)(void *, int, int64_t);
	void (*query_parse_seeking)(void *, int *, int *, int64_t *, int64_t *);
	void (*query_set_seeking)(void *, int, int, int64_t, int64_t);
	void (*query_set_scheduling)(void *, int, int, int, int);
	void (*query_add_scheduling_mode)(void *, int);
	int (*pad_link)(void *, void *);
	unsigned long (*pad_add_probe)(void *, int, int (*)(void *, void *, void *), void *, void (*)(void *));
	void *(*pad_caps)(void *);
	void *(*pad_query_caps)(void *, void *);
	void *(*caps_from_string)(const char *);
	void (*caps_set_simple)(void *, const char *, ...);
	void *(*caps_structure)(const void *, unsigned);
	unsigned (*caps_size)(const void *);
	const char *(*structure_name)(const void *);
	int (*structure_int)(const void *, const char *, int *);
	int (*structure_fraction)(const void *, const char *, int *, int *);
	const char *(*structure_string)(const void *, const char *);
	const void *(*structure_value)(const void *, const char *);
	void *(*value_buffer)(const void *);
	void (*mini_object_unref)(void *);
	uintptr_t (*buffer_type)();
	void *(*buffer_new_allocate)(void *, size_t, void *);
	size_t (*buffer_fill)(void *, size_t, const void *, size_t);
	size_t (*buffer_extract)(void *, size_t, void *, size_t);
	size_t (*buffer_get_size)(void *);
	void (*buffer_set_size)(void *, int64_t);
	void *(*sample_get_buffer)(void *);
	uint64_t (*segment_to_stream_time)(const void *, int, uint64_t);
	void *(*bus_pop_filtered)(void *, uint64_t, int);
	void (*bus_set_sync_handler)(void *, int (*)(void *, void *, void *), void *, void (*)(void *));
	void (*app_src_set_caps)(void *, void *);
	int (*app_src_push_buffer)(void *, void *);
	int (*app_src_end_of_stream)(void *);
	uint64_t (*app_src_level)(void *);
	void *(*app_sink_try_pull_sample)(void *, uint64_t);
	unsigned long (*signal_connect)(void *, const char *, void (*)(), void *, void (*)(void *, void *), int);

	static constexpr int state_null = 1, state_paused = 3, state_playing = 4, format_bytes = 2, format_time = 3, message_error = 1 << 1;
	static constexpr int probe_buffer = 1 << 4 | 1 << 5, probe_ok = 1, probe_remove = 2;
	static constexpr int pad_source = 1, pad_sink = 2, pad_mode_pull = 2, scheduling_seekable = 1, event_flush_start = 2563, event_flush_stop = 5127;
	static constexpr int event_segment = 17934, event_end = 28174;
	static constexpr int query_duration_kind = 5123, query_seeking = 15363, query_scheduling = 38401;
	static constexpr int flow_ok = 0, flow_flushing = -2, flow_end = -3, flow_error = -5;
	static constexpr uint64_t no_time = UINT64_MAX;
};

// The calls, or null on a host without GStreamer.
const Gst *gstreamer();
// Whether a plugin of the host makes elements of this name.
bool gst_has_element(const char *name);

// The members of a GstBuffer that GStreamer reads with macros. They follow its GstMiniObject and its pool and stay there for all of 1.x.
uint32_t gst_buffer_flags(const void *buffer);
uint64_t gst_buffer_time(const void *buffer);
uint64_t gst_buffer_decode_time(const void *buffer);
uint64_t gst_buffer_duration(const void *buffer);
// Where in a file a buffer's bytes are.
void gst_buffer_place(void *buffer, uint64_t offset, uint64_t length);
void gst_buffer_set_times(void *buffer, uint64_t time, uint64_t duration);
// The members of a GstSegment, whose layout is public: what it counts in, and where it starts.
int gst_segment_format(const void *segment);
uint64_t gst_segment_start(const void *segment);
// The kind of a GstMessage, a GstEvent or a GstQuery, right behind its GstMiniObject.
int gst_message_kind(const void *message);
int gst_event_kind(const void *event);
int gst_query_kind(const void *query);

}
