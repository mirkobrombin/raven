#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace raven {

// What the file says of one of its streams.
struct MediaStream {
	bool video = false;
	// GStreamer's name of the format, with the members that tell its kinds apart.
	std::string name, profile, sample_format;
	int version = 0, layer = 0;
	int width = 0, height = 0, rate_numerator = 0, rate_denominator = 0, aspect_x = 1, aspect_y = 1;
	int rate = 0, channels = 0, depth = 0, block = 0, bitrate = 0;
	std::vector<uint8_t> codec_data;
};

// How a stream is wanted: not at all, as the file has it, or decoded into the raw format of these caps.
struct MediaChoice {
	enum Kind { skipped, stored, decoded } kind = skipped;
	std::string caps;
};

struct MediaSample {
	// In nanoseconds from the start of the file; negative when the file does not say.
	int64_t time = -1, duration = -1;
	bool key = true, gap = false;
	std::vector<uint8_t> bytes;
};

// A media file whose bytes the caller hands over as they are asked for, split into its streams and decoded by GStreamer. No call waits:
// `news` is called, from any thread, whenever wanted(), described() or take() may answer something else than before.
class MediaDecoder {
public:
	struct Range {
		uint64_t offset;
		uint32_t length;
	};
	enum class State { waiting, ready, ended, failed };

	// Null on a host without GStreamer. The file has `size` bytes.
	static std::unique_ptr<MediaDecoder> open(uint64_t size, std::function<void()> news);
	virtual ~MediaDecoder() = default;

	// The bytes the decoder waits for, and their arrival; none of them mean the file ends there. Bytes from elsewhere are ignored.
	virtual std::optional<Range> wanted() = 0;
	virtual void feed(uint64_t offset, std::span<const uint8_t> bytes) = 0;
	// Whether the streams are known, and what is known then.
	virtual State described() = 0;
	virtual const std::vector<MediaStream> &streams() const = 0;
	virtual int64_t duration() const = 0;
	// Starts again at a time with the streams wanted as said, one choice for each.
	virtual bool start(std::vector<MediaChoice> choices, int64_t time) = 0;
	// The next sample of a stream, when it is ready.
	virtual State take(size_t stream, MediaSample &sample) = 0;
};

}
