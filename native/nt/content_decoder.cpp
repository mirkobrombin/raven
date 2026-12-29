#include "content_decoder.h"

#ifdef RAVEN_ZLIB
#include <zlib.h>
#endif

namespace raven {

#ifdef RAVEN_ZLIB

namespace {

// Window sizes of inflateInit2: a gzip or zlib stream told by its head, and a deflate stream with none.
constexpr int with_head = 15 + 32, without_head = -15;

}

struct ContentDecoder::State {
	z_stream stream{};
	bool started = false, ended = false, bare = false;

	bool start(int window)
	{
		if (started)
			inflateEnd(&stream);
		stream = {};
		started = inflateInit2(&stream, window) == Z_OK;
		return started;
	}

	~State()
	{
		if (started)
			inflateEnd(&stream);
	}
};

bool ContentDecoder::available() { return true; }

std::unique_ptr<ContentDecoder> ContentDecoder::create(std::string_view coding)
{
	if (coding != "gzip" && coding != "x-gzip" && coding != "deflate")
		return nullptr;
	auto state = std::make_unique<State>();
	if (!state->start(with_head))
		return nullptr;
	// "deflate" stands for a zlib stream, and some servers send one without its head.
	state->bare = coding == "deflate";
	return std::unique_ptr<ContentDecoder>(new ContentDecoder(std::move(state)));
}

bool ContentDecoder::feed(std::string_view bytes, std::string &out)
{
	auto &stream = state->stream;
	stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(bytes.data()));
	stream.avail_in = uInt(bytes.size());
	// A full buffer means that more may come out of what has been taken in already.
	bool full = false;
	while ((stream.avail_in || full) && !state->ended) {
		char buffer[16384];
		stream.next_out = reinterpret_cast<Bytef *>(buffer);
		stream.avail_out = sizeof buffer;
		const int result = inflate(&stream, Z_NO_FLUSH);
		if (result == Z_DATA_ERROR && state->bare && !stream.total_out) {
			state->bare = false;
			if (!state->start(without_head))
				return false;
			return feed(bytes, out);
		}
		if (result != Z_OK && result != Z_STREAM_END && result != Z_BUF_ERROR)
			return false;
		out.append(buffer, sizeof buffer - stream.avail_out);
		full = !stream.avail_out;
		state->ended = result == Z_STREAM_END;
	}
	return true;
}

#else

struct ContentDecoder::State {
};

bool ContentDecoder::available() { return false; }
std::unique_ptr<ContentDecoder> ContentDecoder::create(std::string_view) { return nullptr; }
bool ContentDecoder::feed(std::string_view, std::string &) { return false; }

#endif

ContentDecoder::ContentDecoder(std::unique_ptr<State> state) : state(std::move(state)) {}
ContentDecoder::~ContentDecoder() = default;

}
