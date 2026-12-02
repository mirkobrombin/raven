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

bool wma_decodable(const WmaFormat &format)
{
	const Gst *api = gst();
	const char *name = decoder_name(format);
	void *factory = api && name ? api->factory_find(name) : nullptr;
	if (factory)
		api->object_unref(factory);
	return factory && format.channels && format.block && format.rate;
}

std::vector<float> wma_decode(const WmaFormat &format, std::span<const uint8_t> packets, uint64_t frames)
{
	std::vector<float> decoded;
	const Gst *api = gst();
	if (!wma_decodable(format) || packets.size() % format.block)
		return decoded;
	// The codec data xWMA leaves out, as its encoders set it: for version 2 the flags that turn on the exponent code, the bit reservoir
	// and frames of varying length; for Pro the sample size, the speakers and its own decoding flags.
	std::vector<uint8_t> extra = format.extra;
	if (extra.empty() && format.version == 2)
		extra = {0, 0, 0, 0, 31, 0};
	else if (extra.empty()) {
		const uint32_t mask = format.channels == 1 ? 4 : format.channels == 2 ? 3 : (1u << format.channels) - 1;
		extra.assign(18, 0);
		extra[0] = 16;
		std::memcpy(extra.data() + 2, &mask, sizeof mask);
		extra[14] = 0xe0;
	}
	const std::string description = std::string("appsrc name=source format=time ! ") + decoder_name(format) +
		" ! audioconvert ! audio/x-raw,format=F32LE,layout=interleaved ! appsink name=sink sync=false";
	void *pipeline = api->parse_launch(description.c_str(), nullptr);
	if (!pipeline)
		return decoded;
	void *source = api->bin_get_by_name(pipeline, "source"), *sink = api->bin_get_by_name(pipeline, "sink");
	const std::string caps_text = "audio/x-wma, wmaversion=(int)" + std::to_string(format.version) + ", rate=(int)" +
		std::to_string(format.rate) + ", channels=(int)" + std::to_string(format.channels) + ", bitrate=(int)" +
		std::to_string(format.bytes_per_second * 8) + ", block_align=(int)" + std::to_string(format.block) + ", depth=(int)16";
	void *caps = api->caps_from_string(caps_text.c_str());
	void *codec_data = buffer_of(*api, extra);
	if (source && sink && caps && codec_data) {
		api->caps_set_simple(caps, "codec_data", api->buffer_type(), codec_data, nullptr);
		api->app_src_set_caps(source, caps);
		api->set_state(pipeline, state_playing);
		// Each packet is a buffer of its own, and the end of the stream lets the decoder give out what it still holds.
		for (size_t at = 0; at < packets.size(); at += format.block)
			if (void *packet = buffer_of(*api, packets.subspan(at, format.block)))
				api->app_src_push_buffer(source, packet);
		api->app_src_end_of_stream(source);
		const uint64_t wanted = frames * format.channels;
		while (decoded.size() < wanted) {
			void *sample = api->app_sink_try_pull_sample(sink, 5'000'000'000ull);
			if (!sample)
				break;
			if (void *buffer = api->sample_get_buffer(sample)) {
				const size_t count = std::min<uint64_t>(api->buffer_get_size(buffer) / sizeof(float), wanted - decoded.size());
				decoded.resize(decoded.size() + count);
				api->buffer_extract(buffer, 0, decoded.data() + decoded.size() - count, count * sizeof(float));
			}
			api->mini_object_unref(sample);
		}
		api->set_state(pipeline, state_null);
	}
	for (void *object : {codec_data, caps})
		if (object)
			api->mini_object_unref(object);
	for (void *object : {source, sink, pipeline})
		if (object)
			api->object_unref(object);
	return decoded;
}

}
