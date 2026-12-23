#pragma once

#include <memory>
#include <string>
#include <string_view>

namespace raven {

// Undoes the gzip or deflate coding of a response body as it arrives. Without zlib there is none to make.
class ContentDecoder {
public:
	// A decoder for a Content-Encoding value, or null when it names no coding this knows.
	static std::unique_ptr<ContentDecoder> create(std::string_view coding);
	static bool available();
	~ContentDecoder();
	ContentDecoder(const ContentDecoder &) = delete;
	ContentDecoder &operator=(const ContentDecoder &) = delete;
	// Appends what the bytes decode to; false when they are not what the coding makes.
	bool feed(std::string_view bytes, std::string &out);

private:
	struct State;
	explicit ContentDecoder(std::unique_ptr<State> state);
	std::unique_ptr<State> state;
};

}
