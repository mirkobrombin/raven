#include "xcb_cursor.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <sys/uio.h>
#include <xcb/xcbext.h>

namespace raven {

namespace {

xcb_extension_t render_extension{"RENDER", 0};

enum Request : uint8_t { query_version = 0, query_formats = 1, create_picture = 4, free_picture = 7, create_cursor = 27, create_animated_cursor = 31 };

// Sends a request whose words follow the header the library fills in.
unsigned send(xcb_connection_t *connection, uint8_t opcode, std::vector<uint32_t> words, bool answered)
{
	words.insert(words.begin(), 0);
	iovec parts[3]{};
	parts[2].iov_base = words.data();
	parts[2].iov_len = words.size() * 4;
	xcb_protocol_request_t description{1, &render_extension, opcode, uint8_t(answered ? 0 : 1)};
	return xcb_send_request(connection, 0, parts + 2, &description);
}

std::vector<uint8_t> ask(xcb_connection_t *connection, uint8_t opcode, std::vector<uint32_t> words)
{
	xcb_generic_error_t *error = nullptr;
	auto *const reply = static_cast<uint8_t *>(xcb_wait_for_reply(connection, send(connection, opcode, std::move(words), true), &error));
	std::free(error);
	std::vector<uint8_t> bytes;
	if (reply) {
		uint32_t more = 0;
		std::memcpy(&more, reply + 4, 4);
		bytes.assign(reply, reply + 32 + size_t(more) * 4);
	}
	std::free(reply);
	return bytes;
}

uint32_t number(const std::vector<uint8_t> &bytes, size_t offset, size_t size)
{
	uint32_t value = 0;
	if (offset + size <= bytes.size())
		std::memcpy(&value, &bytes[offset], size);
	return value;
}

}

uint32_t XcbCursorMaker::alpha_format(xcb_connection_t *connection)
{
	if (format)
		return *format;
	format = 0;
	const auto *extension = xcb_get_extension_data(connection, &render_extension);
	if (!extension || !extension->present)
		return 0;
	// Animated cursors came with version 0.8, after the ones with alpha.
	const auto version = ask(connection, query_version, {0, 8});
	if (!number(version, 8, 4) && number(version, 12, 4) < 8)
		return 0;
	const auto formats = ask(connection, query_formats, {});
	const uint32_t count = number(formats, 8, 4);
	for (uint32_t index = 0; index < count; ++index) {
		// Identifier, type (1 direct) and depth, then the shift and the mask of red, green, blue and alpha.
		const size_t at = 32 + size_t(index) * 28;
		if (number(formats, at + 4, 1) == 1 && number(formats, at + 5, 1) == 32 && number(formats, at + 8, 4) == 0x00ff0010 &&
			number(formats, at + 12, 4) == 0x00ff0008 && number(formats, at + 16, 4) == 0x00ff0000 && number(formats, at + 20, 4) == 0x00ff0018) {
			format = number(formats, at, 4);
			break;
		}
	}
	return *format;
}

xcb_cursor_t XcbCursorMaker::make_frame(xcb_connection_t *connection, xcb_window_t root, const CursorPicture::Frame &frame, uint32_t with_alpha)
{
	const xcb_pixmap_t pixmap = xcb_generate_id(connection);
	xcb_create_pixmap(connection, 32, pixmap, root, uint16_t(frame.width), uint16_t(frame.height));
	const xcb_gcontext_t context = xcb_generate_id(connection);
	xcb_create_gc(connection, context, pixmap, 0, nullptr);
	// A request holds so many bytes; a large picture goes in bands of rows.
	const uint32_t stride = frame.width * 4, rows = std::max<uint32_t>(1, (xcb_get_maximum_request_length(connection) * 4 - 32) / stride);
	for (uint32_t row = 0; row < frame.height; row += rows) {
		const uint32_t band = std::min(rows, frame.height - row);
		xcb_put_image(connection, XCB_IMAGE_FORMAT_Z_PIXMAP, pixmap, context, uint16_t(frame.width), uint16_t(band), 0, int16_t(row), 0, 32,
			band * stride, &frame.pixels[size_t(row) * stride]);
	}
	const uint32_t picture = xcb_generate_id(connection);
	send(connection, create_picture, {picture, pixmap, with_alpha, 0}, false);
	const xcb_cursor_t cursor = xcb_generate_id(connection);
	send(connection, create_cursor, {cursor, picture, frame.hotspot_x | frame.hotspot_y << 16}, false);
	send(connection, free_picture, {picture}, false);
	xcb_free_gc(connection, context);
	xcb_free_pixmap(connection, pixmap);
	return cursor;
}

xcb_cursor_t XcbCursorMaker::make(xcb_connection_t *connection, xcb_window_t root, const CursorPicture &picture)
{
	const auto with_alpha = alpha_format(connection);
	if (!with_alpha)
		return XCB_NONE;
	if (picture.frames.size() == 1)
		return make_frame(connection, root, picture.frames.front(), with_alpha);
	std::vector<uint32_t> words{xcb_generate_id(connection)};
	for (const auto &frame : picture.frames) {
		words.push_back(make_frame(connection, root, frame, with_alpha));
		words.push_back(frame.milliseconds);
	}
	const auto cursor = words.front();
	send(connection, create_animated_cursor, words, false);
	// The animated cursor keeps its pictures.
	for (size_t at = 1; at < words.size(); at += 2)
		xcb_free_cursor(connection, words[at]);
	return cursor;
}

}
