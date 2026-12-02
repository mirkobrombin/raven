#include "wma_decoder.h"

#include <algorithm>
#include <cstring>
#include <dlfcn.h>
#include <memory>
#include <mutex>
#include <string>

namespace raven {

namespace {

// The GStreamer calls the decoder makes, loaded at the first use: the runtime does not link GStreamer, and works without it.
struct Gst {
	int (*init_check)(int *, char ***, void **);
	void *(*parse_launch)(const char *, void **);
	void *(*bin_get_by_name)(void *, const char *);
	int (*set_state)(void *, int);
	void (*object_unref)(void *);
	void *(*factory_find)(const char *);
	void *(*caps_from_string)(const char *);
	void (*caps_set_simple)(void *, const char *, ...);
	void (*mini_object_unref)(void *);
	uintptr_t (*buffer_type)();
	void *(*buffer_new_allocate)(void *, size_t, void *);
	size_t (*buffer_fill)(void *, size_t, const void *, size_t);
	size_t (*buffer_extract)(void *, size_t, void *, size_t);
	size_t (*buffer_get_size)(void *);
	void *(*sample_get_buffer)(void *);
	void (*app_src_set_caps)(void *, void *);
	int (*app_src_push_buffer)(void *, void *);
	int (*app_src_end_of_stream)(void *);
	void *(*app_sink_try_pull_sample)(void *, uint64_t);
};

constexpr int state_null = 1, state_playing = 4;

const Gst *gst()
{
	static const std::unique_ptr<Gst> loaded = []() -> std::unique_ptr<Gst> {
		void *core = ::dlopen("libgstreamer-1.0.so.0", RTLD_NOW | RTLD_LOCAL), *app = ::dlopen("libgstapp-1.0.so.0", RTLD_NOW | RTLD_LOCAL);
		if (!core || !app)
			return nullptr;
		auto api = std::make_unique<Gst>();
		bool complete = true;
		const auto bind = [&complete](void *library, auto &slot, const char *name) {
			slot = reinterpret_cast<std::remove_reference_t<decltype(slot)>>(::dlsym(library, name));
			complete = complete && slot;
		};
		bind(core, api->init_check, "gst_init_check");
		bind(core, api->parse_launch, "gst_parse_launch");
		bind(core, api->bin_get_by_name, "gst_bin_get_by_name");
		bind(core, api->set_state, "gst_element_set_state");
		bind(core, api->object_unref, "gst_object_unref");
		bind(core, api->factory_find, "gst_element_factory_find");
		bind(core, api->caps_from_string, "gst_caps_from_string");
		bind(core, api->caps_set_simple, "gst_caps_set_simple");
		bind(core, api->mini_object_unref, "gst_mini_object_unref");
		bind(core, api->buffer_type, "gst_buffer_get_type");
		bind(core, api->buffer_new_allocate, "gst_buffer_new_allocate");
		bind(core, api->buffer_fill, "gst_buffer_fill");
		bind(core, api->buffer_extract, "gst_buffer_extract");
		bind(core, api->buffer_get_size, "gst_buffer_get_size");
		bind(core, api->sample_get_buffer, "gst_sample_get_buffer");
		bind(app, api->app_src_set_caps, "gst_app_src_set_caps");
		bind(app, api->app_src_push_buffer, "gst_app_src_push_buffer");
		bind(app, api->app_src_end_of_stream, "gst_app_src_end_of_stream");
		bind(app, api->app_sink_try_pull_sample, "gst_app_sink_try_pull_sample");
		if (!complete || !api->init_check(nullptr, nullptr, nullptr))
			return nullptr;
		return api;
	}();
	return loaded.get();
}

// GStreamer's libav decoder for the version.
const char *decoder_name(const WmaFormat &format)
{
	return format.version == 2 ? "avdec_wmav2" : format.version == 3 ? "avdec_wmapro" : nullptr;
}

void *buffer_of(const Gst &api, std::span<const uint8_t> bytes)
{
	void *buffer = api.buffer_new_allocate(nullptr, bytes.size(), nullptr);
	if (buffer)
		api.buffer_fill(buffer, 0, bytes.data(), bytes.size());
	return buffer;
}

}

}
