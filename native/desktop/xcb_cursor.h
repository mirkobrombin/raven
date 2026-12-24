#pragma once

#include "cursor_picture.h"

#include <optional>
#include <xcb/xcb.h>

namespace raven {

// Server cursors with the pictures of a program's cursor, through the RENDER extension: ones with alpha, and animated ones, which the
// server moves on by itself.
class XcbCursorMaker {
public:
	// A cursor the caller frees, or XCB_NONE where the server cannot show pictures with alpha.
	xcb_cursor_t make(xcb_connection_t *connection, xcb_window_t root, const CursorPicture &picture);

private:
	uint32_t alpha_format(xcb_connection_t *connection);
	xcb_cursor_t make_frame(xcb_connection_t *connection, xcb_window_t root, const CursorPicture::Frame &frame, uint32_t format);

	// The server's name for 32-bit pixels with alpha, once it was asked; 0 when it has none.
	std::optional<uint32_t> format;
};

}
