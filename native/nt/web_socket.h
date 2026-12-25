#pragma once

#include <openssl/ssl.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>

namespace raven {

// The WebSocket protocol (RFC 6455) over a connection that a request has upgraded. One thread may read while another writes: the calls on
// the connection take turns, and none holds it while it waits for the network. No call touches guest memory.
class WebSocket {
public:
	// The kinds of WINHTTP_WEB_SOCKET_BUFFER_TYPE: a fragment has more of its message behind it.
	enum class Kind : uint32_t { binary_message, binary_fragment, text_message, text_fragment, close };

	// The connection and the session on it, null for a plain one, stay with their owner; a readable `cancelled` ends every wait.
	WebSocket(int descriptor, SSL *tls, int cancelled, std::string input);

	// A random key for the request, and whether the server's answer proves that it read it.
	static std::string make_key();
	static bool accepts(const std::string &key, std::string_view answer);

	uint32_t send(Kind kind, std::string_view data);
	// Up to `room` bytes of the message that is arriving, and what they are.
	uint32_t receive(size_t room, std::string &data, Kind &kind);
	// Tells the server that no more will be sent; close() also waits for it to say the same.
	uint32_t shut_down(uint16_t status, std::string_view reason);
	uint32_t close(uint16_t status, std::string_view reason);

	bool closed_by_server() const { return server_closed; }
	uint16_t close_status() const { return status; }
	const std::string &close_reason() const { return reason; }

private:
	enum Opcode : uint8_t { continuation = 0, text = 1, binary = 2, closing = 8, ping = 9, pong = 10 };

	uint32_t wait(short events, int timeout) const;
	uint32_t write(std::string_view bytes);
	uint32_t write_frame(Opcode opcode, bool last, std::string_view data);
	uint32_t read_some();
	uint32_t need(size_t count);
	uint32_t read_frame();

	const int descriptor;
	SSL *const tls;
	const int cancelled;
	// Guards the session, which reading and writing both change, and the order of the frames written.
	std::mutex session, writing;
	std::string input;
	// What is left of the frame being read, whether it is its message's last and what the message holds.
	uint64_t remaining = 0;
	bool in_frame = false, last_frame = true, is_text = false;
	bool sending_message = false;
	std::atomic<bool> own_closed{false}, server_closed{false};
	uint16_t status = 0;
	std::string reason;
};

}
