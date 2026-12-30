#include "gstreamer.h"

#include <cstring>
#include <dlfcn.h>
#include <memory>
#include <type_traits>

namespace raven {

const Gst *gstreamer()
{
	static const std::unique_ptr<Gst> loaded = []() -> std::unique_ptr<Gst> {
		void *core = ::dlopen("libgstreamer-1.0.so.0", RTLD_NOW | RTLD_LOCAL), *app = ::dlopen("libgstapp-1.0.so.0", RTLD_NOW | RTLD_LOCAL),
			 *object = ::dlopen("libgobject-2.0.so.0", RTLD_NOW | RTLD_LOCAL);
		if (!core || !app || !object)
			return nullptr;
		auto api = std::make_unique<Gst>();
		bool complete = true;
		const auto bind = [&complete](void *library, auto &slot, const char *name) {
			slot = reinterpret_cast<std::remove_reference_t<decltype(slot)>>(::dlsym(library, name));
			complete = complete && slot;
		};
		bind(core, api->init_check, "gst_init_check");
		bind(core, api->parse_launch, "gst_parse_launch");
		bind(core, api->parse_bin, "gst_parse_bin_from_description");
		bind(core, api->bin_get_by_name, "gst_bin_get_by_name");
		bind(core, api->pipeline_new, "gst_pipeline_new");
		bind(core, api->bin_new, "gst_bin_new");
		bind(core, api->bin_add, "gst_bin_add");
		bind(core, api->set_state, "gst_element_set_state");
		bind(core, api->sync_state, "gst_element_sync_state_with_parent");
		bind(core, api->static_pad, "gst_element_get_static_pad");
		bind(core, api->ghost_pad, "gst_ghost_pad_new");
		bind(core, api->add_pad, "gst_element_add_pad");
		bind(core, api->element_bus, "gst_element_get_bus");
		bind(core, api->pad_peer_query_duration, "gst_pad_peer_query_duration");
		bind(core, api->event_new_seek, "gst_event_new_seek");
		bind(core, api->event_parse_segment, "gst_event_parse_segment");
		bind(core, api->pad_push_event, "gst_pad_push_event");
		bind(core, api->object_unref, "gst_object_unref");
		bind(core, api->factory_find, "gst_element_factory_find");
		bind(core, api->factory_make, "gst_element_factory_make");
		bind(core, api->pad_new, "gst_pad_new");
		bind(core, api->pad_set_private, "gst_pad_set_element_private");
		bind(core, api->pad_private, "gst_pad_get_element_private");
		bind(core, api->pad_set_getrange, "gst_pad_set_getrange_function_full");
		bind(core, api->pad_set_activatemode, "gst_pad_set_activatemode_function_full");
		bind(core, api->pad_set_chain, "gst_pad_set_chain_function_full");
		bind(core, api->pad_set_event, "gst_pad_set_event_function_full");
		bind(core, api->pad_set_query, "gst_pad_set_query_function_full");
		bind(core, api->pad_query_default, "gst_pad_query_default");
		bind(core, api->query_parse_duration, "gst_query_parse_duration");
		bind(core, api->query_set_duration, "gst_query_set_duration");
		bind(core, api->query_parse_seeking, "gst_query_parse_seeking");
		bind(core, api->query_set_seeking, "gst_query_set_seeking");
		bind(core, api->query_set_scheduling, "gst_query_set_scheduling");
		bind(core, api->query_add_scheduling_mode, "gst_query_add_scheduling_mode");
		bind(core, api->pad_link, "gst_pad_link");
		bind(core, api->pad_add_probe, "gst_pad_add_probe");
		bind(core, api->pad_caps, "gst_pad_get_current_caps");
		bind(core, api->pad_query_caps, "gst_pad_query_caps");
		bind(core, api->caps_from_string, "gst_caps_from_string");
		bind(core, api->caps_set_simple, "gst_caps_set_simple");
		bind(core, api->caps_structure, "gst_caps_get_structure");
		bind(core, api->caps_size, "gst_caps_get_size");
		bind(core, api->structure_name, "gst_structure_get_name");
		bind(core, api->structure_int, "gst_structure_get_int");
		bind(core, api->structure_fraction, "gst_structure_get_fraction");
		bind(core, api->structure_string, "gst_structure_get_string");
		bind(core, api->structure_value, "gst_structure_get_value");
		bind(core, api->mini_object_unref, "gst_mini_object_unref");
		bind(core, api->buffer_type, "gst_buffer_get_type");
		bind(core, api->buffer_new_allocate, "gst_buffer_new_allocate");
		bind(core, api->buffer_fill, "gst_buffer_fill");
		bind(core, api->buffer_extract, "gst_buffer_extract");
		bind(core, api->buffer_get_size, "gst_buffer_get_size");
		bind(core, api->buffer_set_size, "gst_buffer_set_size");
		bind(core, api->sample_get_buffer, "gst_sample_get_buffer");
		bind(core, api->segment_to_stream_time, "gst_segment_to_stream_time");
		bind(core, api->bus_pop_filtered, "gst_bus_timed_pop_filtered");
		bind(core, api->bus_set_sync_handler, "gst_bus_set_sync_handler");
		bind(app, api->app_src_set_caps, "gst_app_src_set_caps");
		bind(app, api->app_src_push_buffer, "gst_app_src_push_buffer");
		bind(app, api->app_src_end_of_stream, "gst_app_src_end_of_stream");
		bind(app, api->app_src_level, "gst_app_src_get_current_level_bytes");
		bind(app, api->app_sink_try_pull_sample, "gst_app_sink_try_pull_sample");
		bind(object, api->value_buffer, "g_value_get_boxed");
		bind(object, api->error_free, "g_error_free");
		bind(object, api->signal_connect, "g_signal_connect_data");
		if (!complete || !api->init_check(nullptr, nullptr, nullptr))
			return nullptr;
		return api;
	}();
	return loaded.get();
}

bool gst_has_element(const char *name)
{
	const Gst *api = gstreamer();
	void *factory = api && name ? api->factory_find(name) : nullptr;
	if (factory)
		api->object_unref(factory);
	return factory != nullptr;
}

namespace {

template <typename Value> Value member(const void *buffer, size_t offset)
{
	Value value;
	std::memcpy(&value, static_cast<const uint8_t *>(buffer) + offset, sizeof value);
	return value;
}

}

uint32_t gst_buffer_flags(const void *buffer) { return member<uint32_t>(buffer, 16); }
uint64_t gst_buffer_time(const void *buffer) { return member<uint64_t>(buffer, 72); }
uint64_t gst_buffer_decode_time(const void *buffer) { return member<uint64_t>(buffer, 80); }
uint64_t gst_buffer_duration(const void *buffer) { return member<uint64_t>(buffer, 88); }
int gst_segment_format(const void *segment) { return member<int>(segment, 24); }
uint64_t gst_segment_start(const void *segment) { return member<uint64_t>(segment, 48); }
int gst_message_kind(const void *message) { return member<int>(message, 64); }
int gst_event_kind(const void *event) { return member<int>(event, 64); }
int gst_query_kind(const void *query) { return member<int>(query, 64); }

void gst_buffer_place(void *buffer, uint64_t offset, uint64_t length)
{
	const uint64_t place[] = {offset, offset + length};
	std::memcpy(static_cast<uint8_t *>(buffer) + 96, place, sizeof place);
}

void gst_buffer_set_times(void *buffer, uint64_t time, uint64_t duration)
{
	const uint64_t times[] = {time, Gst::no_time, duration};
	std::memcpy(static_cast<uint8_t *>(buffer) + 72, times, sizeof times);
}

}
