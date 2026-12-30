#pragma once

#include "media_decoder.h"

namespace raven {

// One stream of a file that is being made: the caps of the samples that are handed over, and the elements that turn them into what the
// file keeps.
struct MediaTrack {
	std::string caps, chain;
};

// A media file made from samples: GStreamer encodes them and puts them together, and the caller takes the bytes of the file and writes
// them where they belong. A format may go back and fill in what it knew only at the end, so the pieces are not always in order. No call
// waits: `news` is called, from any thread, whenever write() or take() may answer something else than before.
class MediaEncoder {
public:
	struct Piece {
		uint64_t offset = 0;
		std::vector<uint8_t> bytes;
		// Of a stream without a file around it: when the sample is shown and decoded, in nanoseconds.
		int64_t time = -1, duration = -1, decode_time = INT64_MIN;
		bool key = true;
	};
	using State = MediaDecoder::State;

	// `file` is the element that makes the file from the streams. Null when the host lacks one of the elements.
	static std::unique_ptr<MediaEncoder> open(const std::string &file, const std::vector<MediaTrack> &tracks, std::function<void()> news);
	virtual ~MediaEncoder() = default;

	// Hands over the next sample of a stream: waiting while the ones before it are too many.
	virtual State write(size_t track, const MediaSample &sample) = 0;
	// Nothing more comes on a stream.
	virtual void end(size_t track) = 0;
	// The next bytes of the file; ended when all of them were taken.
	virtual State take(Piece &piece) = 0;
};

}
