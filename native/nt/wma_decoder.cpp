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


}

}
