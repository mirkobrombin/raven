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
