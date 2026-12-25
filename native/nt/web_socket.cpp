#include "web_socket.h"

#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/sha.h>

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <span>
#include <utility>

namespace raven {

namespace {

constexpr uint32_t error_invalid_operation = 4317, winhttp_timeout = 12002, winhttp_operation_cancelled = 12017, winhttp_connection_error = 12030,
	winhttp_invalid_server_response = 12152;
// WINHTTP_OPTION_WEB_SOCKET_KEEPALIVE_INTERVAL and WINHTTP_OPTION_WEB_SOCKET_CLOSE_TIMEOUT as they are without being set, in milliseconds.
constexpr int keep_alive = 30000, close_timeout = 10000;
constexpr size_t longest_control = 125;

std::string base64(std::span<const uint8_t> bytes)
{
	std::string text(4 * ((bytes.size() + 2) / 3) + 1, '\0');
	text.resize(size_t(EVP_EncodeBlock(reinterpret_cast<uint8_t *>(text.data()), bytes.data(), int(bytes.size()))));
	return text;
}

}

WebSocket::WebSocket(int descriptor, SSL *tls, int cancelled, std::string input)
	: descriptor(descriptor), tls(tls), cancelled(cancelled), input(std::move(input))
{
	// A reading waits outside the lock of the connection, so that something can be sent meanwhile.
	::fcntl(descriptor, F_SETFL, ::fcntl(descriptor, F_GETFL) | O_NONBLOCK);
}

std::string WebSocket::make_key()
{
	std::array<uint8_t, 16> bytes{};
	RAND_bytes(bytes.data(), int(bytes.size()));
	return base64(bytes);
}

bool WebSocket::accepts(const std::string &key, std::string_view answer)
{
	const std::string proof = key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
	std::array<uint8_t, SHA_DIGEST_LENGTH> digest{};
	SHA1(reinterpret_cast<const uint8_t *>(proof.data()), proof.size(), digest.data());
	return base64(digest) == answer;
}

uint32_t WebSocket::wait(short events, int timeout) const
{
	pollfd ready[]{{descriptor, events, 0}, {cancelled, POLLIN, 0}};
	const int found = ::poll(ready, 2, timeout);
	if (found > 0 && ready[1].revents)
		return winhttp_operation_cancelled;
	return found > 0 ? 0 : winhttp_timeout;
}

uint32_t WebSocket::write(std::string_view bytes)
{
	while (!bytes.empty()) {
		short events = POLLOUT;
		{
			const std::scoped_lock lock(session);
			const long sent = tls ? SSL_write(tls, bytes.data(), int(std::min<size_t>(bytes.size(), 1 << 20)))
				: ::send(descriptor, bytes.data(), bytes.size(), MSG_NOSIGNAL);
			if (sent > 0) {
				bytes.remove_prefix(size_t(sent));
				continue;
			}
			const int why = tls ? SSL_get_error(tls, int(sent)) : 0;
			if (tls ? why != SSL_ERROR_WANT_READ && why != SSL_ERROR_WANT_WRITE : errno != EAGAIN)
				return winhttp_connection_error;
			if (why == SSL_ERROR_WANT_READ)
				events = POLLIN;
		}
		if (const auto error = wait(events, keep_alive))
			return error;
	}
	return 0;
}

// Every frame a client sends is masked with a key of its own.
uint32_t WebSocket::write_frame(Opcode opcode, bool last, std::string_view data)
{
	std::string frame(1, char(opcode | (last ? 0x80 : 0)));
	if (data.size() <= longest_control) {
		frame += char(0x80 | data.size());
	} else {
		const int width = data.size() <= 0xffff ? 2 : 8;
		frame += char(0x80 | (width == 2 ? 126 : 127));
		for (int at = width - 1; at >= 0; --at)
			frame += char(uint64_t(data.size()) >> (8 * at));
	}
	std::array<uint8_t, 4> mask{};
	RAND_bytes(mask.data(), int(mask.size()));
	frame.append(reinterpret_cast<const char *>(mask.data()), mask.size());
	const size_t start = frame.size();
	frame += data;
	for (size_t at = 0; at < data.size(); ++at)
		frame[start + at] = char(uint8_t(frame[start + at]) ^ mask[at % 4]);
	return write(frame);
}

uint32_t WebSocket::send(Kind kind, std::string_view data)
{
	const std::scoped_lock turn(writing);
	if (own_closed || kind == Kind::close)
		return error_invalid_operation;
	const bool last = kind == Kind::binary_message || kind == Kind::text_message;
	const auto opcode = sending_message ? continuation : kind == Kind::text_message || kind == Kind::text_fragment ? text : binary;
	const auto error = write_frame(opcode, last, data);
	sending_message = !last;
	return error;
}

// More bytes from the connection. A connection that stays silent gets a frame that asks for no answer, which keeps it open.
uint32_t WebSocket::read_some()
{
	std::array<char, 16384> buffer;
	for (;;) {
		short events = POLLIN;
		{
			const std::scoped_lock lock(session);
			const long got = tls ? SSL_read(tls, buffer.data(), int(buffer.size())) : ::recv(descriptor, buffer.data(), buffer.size(), 0);
			if (got > 0) {
				input.append(buffer.data(), size_t(got));
				return 0;
			}
			const int why = tls ? SSL_get_error(tls, int(got)) : 0;
			if (tls ? why != SSL_ERROR_WANT_READ && why != SSL_ERROR_WANT_WRITE : !got || errno != EAGAIN)
				return winhttp_connection_error;
			if (why == SSL_ERROR_WANT_WRITE)
				events = POLLOUT;
		}
		const auto error = wait(events, own_closed ? close_timeout : keep_alive);
		if (error == winhttp_timeout && !own_closed) {
			const std::scoped_lock turn(writing);
			if (const auto failed = write_frame(pong, true, {}))
				return failed;
		} else if (error) {
			return error;
		}
	}
}

uint32_t WebSocket::need(size_t count)
{
	while (input.size() < count)
		if (const auto error = read_some())
			return error;
	return 0;
}

// The head of the next frame with data, after answering the control frames before it. The server's close ends the reading.
uint32_t WebSocket::read_frame()
{
	for (;;) {
		if (const auto error = need(2))
			return error;
		const uint8_t first = uint8_t(input[0]), second = uint8_t(input[1]);
		const auto opcode = Opcode(first & 0x0f);
		const size_t width = (second & 0x7f) == 126 ? 2 : (second & 0x7f) == 127 ? 8 : 0;
		// No extension was asked for, so the reserved bits are clear, and a server never masks.
		if ((first & 0x70) || (second & 0x80))
			return winhttp_invalid_server_response;
		if (const auto error = need(2 + width))
			return error;
		uint64_t size = width ? 0 : second & 0x7f;
		for (size_t at = 0; at < width; ++at)
			size = size << 8 | uint8_t(input[2 + at]);
		if (opcode == continuation || opcode == text || opcode == binary) {
			if ((opcode == continuation) == last_frame)
				return winhttp_invalid_server_response;
			input.erase(0, 2 + width);
			if (opcode != continuation)
				is_text = opcode == text;
			remaining = size;
			last_frame = first & 0x80;
			in_frame = true;
			return 0;
		}
		if (size > longest_control || !(first & 0x80) || (opcode != closing && opcode != ping && opcode != pong))
			return winhttp_invalid_server_response;
		if (const auto error = need(2 + size_t(size)))
			return error;
		const std::string data = input.substr(2, size_t(size));
		input.erase(0, 2 + size_t(size));
		if (opcode == ping) {
			const std::scoped_lock turn(writing);
			if (!own_closed)
				if (const auto error = write_frame(pong, true, data))
					return error;
		} else if (opcode == closing) {
			// Without a status the frame says that there is none, WINHTTP_WEB_SOCKET_EMPTY_CLOSE_STATUS.
			status = data.size() >= 2 ? uint16_t(uint8_t(data[0]) << 8 | uint8_t(data[1])) : 1005;
			reason = data.size() > 2 ? data.substr(2) : std::string();
			server_closed = true;
			return 0;
		}
	}
}

uint32_t WebSocket::receive(size_t room, std::string &data, Kind &kind)
{
	data.clear();
	if (server_closed)
		return error_invalid_operation;
	if (!in_frame)
		if (const auto error = read_frame())
			return error;
	if (server_closed) {
		kind = Kind::close;
		return 0;
	}
	if (remaining && input.empty())
		if (const auto error = read_some())
			return error;
	const size_t taken = size_t(std::min<uint64_t>({remaining, input.size(), room}));
	data = input.substr(0, taken);
	input.erase(0, taken);
	remaining -= taken;
	in_frame = remaining != 0;
	const bool whole = !in_frame && last_frame;
	kind = is_text ? whole ? Kind::text_message : Kind::text_fragment : whole ? Kind::binary_message : Kind::binary_fragment;
	return 0;
}

uint32_t WebSocket::shut_down(uint16_t code, std::string_view why)
{
	const std::scoped_lock turn(writing);
	if (own_closed)
		return error_invalid_operation;
	std::string data;
	if (code != 1005) {
		data += char(code >> 8);
		data += char(code);
		data += why;
	}
	own_closed = true;
	return write_frame(closing, true, data);
}

uint32_t WebSocket::close(uint16_t code, std::string_view why)
{
	if (!own_closed)
		if (const auto error = shut_down(code, why))
			return error;
	// What is still on its way before the server's answer has no reader any more.
	std::string dropped;
	Kind kind;
	while (!server_closed)
		if (const auto error = receive(SIZE_MAX, dropped, kind))
			return error;
	return 0;
}

}
