#include "authenticode.h"
#include "child_process.h"
#include "content_decoder.h"
#include "kernel_context.h"
#include "sandbox.h"
#include "text.h"
#include "web_socket.h"

#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#include <fnmatch.h>
#include <netdb.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <deque>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>

namespace raven {

namespace {

// Error codes of the WinINet documentation.
constexpr uint32_t internet_operation_cancelled = 12017;
constexpr uint32_t error_invalid_handle = 6, error_insufficient_buffer = 122, error_invalid_parameter = 87, internet_timeout = 12002,
	internet_invalid_option = 12009, internet_invalid_url = 12005, internet_unrecognized_scheme = 12006, internet_name_not_resolved = 12007,
	internet_incorrect_handle_type = 12018, internet_connection_aborted = 12030, internet_connection_reset = 12031,
	internet_cannot_connect = 12029, internet_date_invalid = 12037, internet_cn_invalid = 12038, internet_invalid_ca = 12045,
	internet_security_failure = 12157, http_header_not_found = 12150, http_invalid_server_response = 12152, http_redirect_failed = 12156;
// Request flags and security flags that change how a request is made.
constexpr uint32_t flag_secure = 0x00800000, flag_no_auto_redirect = 0x00200000, flag_ignore_cn = 0x00001000, flag_ignore_date = 0x00002000;
constexpr uint32_t security_ignore_unknown_ca = 0x100, security_ignore_cn = 0x1000, security_ignore_date = 0x2000, security_secure = 0x1;
constexpr uint32_t query_flag_number = 0x20000000, query_flag_number64 = 0x08000000, query_flag_request = 0x80000000, query_modifiers = 0xf8000000;

bool tracing()
{
	static const bool value = std::getenv("RAVEN_TRACE_WININET");
	return value;
}

std::string lower(std::string text)
{
	for (auto &character : text) character = char(std::tolower(static_cast<unsigned char>(character)));
	return text;
}

std::string trim(std::string_view text)
{
	const auto first = text.find_first_not_of(" \t"), last = text.find_last_not_of(" \t");
	return first == text.npos ? std::string() : std::string(text.substr(first, last - first + 1));
}

using TlsContext = std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)>;
using TlsSession = std::unique_ptr<SSL, decltype(&SSL_free)>;

// A connection whose last response was read to its end and that the server keeps open, waiting for the next request to the same server.
struct IdleConnection {
	int descriptor = -1;
	TlsContext tls_context{nullptr, SSL_CTX_free};
	TlsSession tls{nullptr, SSL_free};
};

// Connections kept alive between requests, by server, port, scheme and the certificate checks they were opened with, as WinINet keeps
// them: a program that reads a file in many small ranges pays for one connection, not for one per range.
class ConnectionPool {
public:
	static ConnectionPool &instance()
	{
		static ConnectionPool pool;
		return pool;
	}

	void put(const std::string &key, IdleConnection connection)
	{
		std::lock_guard lock(mutex);
		auto &idle = connections[key];
		if (idle.size() >= 8) {
			close(idle.front());
			idle.erase(idle.begin());
		}
		idle.push_back(std::move(connection));
	}

	// The most recently used connection the server has not closed meanwhile, if any.
	std::optional<IdleConnection> take(const std::string &key)
	{
		std::lock_guard lock(mutex);
		auto &idle = connections[key];
		while (!idle.empty()) {
			auto connection = std::move(idle.back());
			idle.pop_back();
			// Bytes or the end of the stream on a connection that owes nothing mean the server has given it up.
			pollfd ready{connection.descriptor, POLLIN, 0};
			if (::poll(&ready, 1, 0) == 0)
				return connection;
			close(connection);
		}
		return std::nullopt;
	}

private:
	static void close(IdleConnection &connection)
	{
		connection.tls.reset();
		if (connection.descriptor >= 0) ::close(connection.descriptor);
		connection.descriptor = -1;
	}

	std::mutex mutex;
	std::map<std::string, std::vector<IdleConnection>> connections;
};

// Ends the waits of an exchange from another thread, when the program closes the request.
class Cancellation {
public:
	Cancellation() : event(::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) {}
	~Cancellation()
	{
		if (event >= 0)
			::close(event);
	}
	Cancellation(const Cancellation &) = delete;
	Cancellation &operator=(const Cancellation &) = delete;
	void cancel() const { ::eventfd_write(event, 1); }
	int descriptor() const { return event; }

private:
	int event;
};

// The server a request is for, and the proxy it goes through if any. A secure one goes through a tunnel the proxy opens on request, with
// the header lines that are for the proxy itself.
struct Destination {
	std::string host;
	uint16_t port = 80;
	bool secure = false;
	uint32_t security = 0;
	std::string proxy_host, proxy_lines;
	uint16_t proxy_port = 0;
};

// One HTTP exchange: it runs on a host thread while the guest thread that asked waits, so it never touches guest memory. Its connection
// comes from the pool when one to the same server is idle, and goes back there when the response was read to its end.
struct Exchange {
	int descriptor = -1;
	TlsContext tls_context{nullptr, SSL_CTX_free};
	TlsSession tls{nullptr, SSL_free};
	std::string pool_key;
	bool reused = false;
	std::shared_ptr<Cancellation> cancellation;
	// Undoes the coding of the body when the program asked for that.
	bool decompress = false;
	std::unique_ptr<ContentDecoder> decoder;
	std::chrono::milliseconds connect_timeout{60000}, receive_timeout{60000};
	std::string input, body;
	std::string version, status_text;
	uint32_t status = 0;
	std::vector<std::pair<std::string, std::string>> headers;
	// How the body ends: after a length, after the last chunk, or when the server closes.
	enum class Framing { length, chunked, close } framing = Framing::close;
	uint64_t remaining = 0;
	bool finished = false;

	~Exchange()
	{
		if (descriptor >= 0 && keeps_connection()) {
			ConnectionPool::instance().put(pool_key, IdleConnection{descriptor, std::move(tls_context), std::move(tls)});
			return;
		}
		tls.reset();
		if (descriptor >= 0) ::close(descriptor);
	}

	// HTTP/1.1 keeps a connection unless either side says close; HTTP/1.0 only when the server says keep-alive. Only a response read to its
	// end with nothing after it leaves the connection ready for another request.
	bool keeps_connection() const
	{
		// After an upgrade the connection speaks another protocol.
		if (pool_key.empty() || !finished || framing == Framing::close || !input.empty() || !status || status == 101) return false;
		bool keep = version == "HTTP/1.1";
		for (const auto &[name, value] : headers)
			if (lower(name) == "connection") {
				const auto option = lower(value);
				if (option.find("close") != option.npos) return false;
				if (option.find("keep-alive") != option.npos) keep = true;
			}
		return keep;
	}

	// Opens the connection, sends the request and reads the response head. A reused connection the server closed before answering is
	// replaced by a new one and the request sent again.
	uint32_t request(const Destination &to, const std::string &data)
	{
		pool_key = to.host + ":" + std::to_string(to.port) + (to.secure ? ":tls:" + std::to_string(to.security) : ":plain");
		if (!to.proxy_host.empty())
			pool_key += ":" + to.proxy_host + ":" + std::to_string(to.proxy_port) + ":" + to.proxy_lines;
		if (auto idle = ConnectionPool::instance().take(pool_key)) {
			descriptor = idle->descriptor;
			tls_context = std::move(idle->tls_context);
			tls = std::move(idle->tls);
			reused = true;
			const uint32_t error = send(data);
			if (!error && !read_head()) return 0;
			tls.reset();
			::close(descriptor);
			descriptor = -1;
			reused = false;
			input.clear();
			forget_head();
		}
		const bool proxied = !to.proxy_host.empty();
		if (const auto failed = open(proxied ? to.proxy_host : to.host, proxied ? to.proxy_port : to.port)) return failed;
		if (proxied && to.secure) {
			if (const auto failed = tunnel(to)) return failed;
			// The proxy's refusal is the answer to the request, as a demand for credentials is.
			if (status) {
				pool_key.clear();
				return 0;
			}
		}
		if (to.secure)
			if (const auto failed = handshake(to.host, to.security)) return failed;
		if (const auto failed = send(data)) return failed;
		return read_head();
	}

	void forget_head()
	{
		headers.clear();
		decoder.reset();
		status = 0;
		finished = false;
	}

	// Asks the proxy to pass on what follows; the status stays zero when it does.
	uint32_t tunnel(const Destination &to)
	{
		const std::string server = to.host + ":" + std::to_string(to.port);
		if (const auto error = send("CONNECT " + server + " HTTP/1.1\r\nHost: " + server + "\r\n" + to.proxy_lines + "\r\n")) return error;
		if (const auto error = read_head()) return error;
		if (status / 100 != 2) return 0;
		// Nothing may come before the handshake from here.
		if (!input.empty()) return http_invalid_server_response;
		forget_head();
		return 0;
	}

	uint32_t open(const std::string &host, uint16_t port)
	{
		addrinfo hints{}, *found = nullptr;
		hints.ai_socktype = SOCK_STREAM;
		// Without the network only the computer itself answers.
		if (!sandbox().network() && host != "localhost")
			hints.ai_flags = AI_NUMERICHOST;
		if (::getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &found) || !found)
			return internet_name_not_resolved;
		uint32_t error = internet_cannot_connect;
		for (auto *entry = found; entry && descriptor < 0; entry = entry->ai_next) {
			if (!sandbox().reaches(entry->ai_addr, entry->ai_addrlen))
				continue;
			const int attempt = ::socket(entry->ai_family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
			if (attempt < 0) continue;
			if (::connect(attempt, entry->ai_addr, entry->ai_addrlen) && errno != EINPROGRESS) { ::close(attempt); continue; }
			int failure = 0;
			socklen_t size = sizeof failure;
			const uint32_t waited = wait_for(attempt, POLLOUT, connect_timeout);
			if (waited || ::getsockopt(attempt, SOL_SOCKET, SO_ERROR, &failure, &size) || failure) {
				if (waited) error = waited;
				::close(attempt);
				if (waited == internet_operation_cancelled) break;
				continue;
			}
			descriptor = attempt;
		}
		::freeaddrinfo(found);
		return descriptor < 0 ? error : 0;
	}

	uint32_t handshake(const std::string &host, uint32_t security)
	{
		tls_context.reset(SSL_CTX_new(TLS_client_method()));
		if (!tls_context) return internet_security_failure;
		// The roots Windows trusts: the host's bundle and the Microsoft roots beside the runtime, which update servers chain to.
		if (X509_STORE *roots = trust_anchors())
			SSL_CTX_set1_cert_store(tls_context.get(), roots);
		else
			SSL_CTX_set_default_verify_paths(tls_context.get());
		tls.reset(SSL_new(tls_context.get()));
		if (!tls || !SSL_set_fd(tls.get(), descriptor)) return internet_security_failure;
		SSL_set_tlsext_host_name(tls.get(), host.c_str());
		if (!(security & security_ignore_cn)) SSL_set1_host(tls.get(), host.c_str());
		// The certificate is judged after the handshake, so each check the program waived can be left out.
		SSL_set_verify(tls.get(), SSL_VERIFY_NONE, nullptr);
		for (;;) {
			const int done = SSL_connect(tls.get());
			if (done == 1) break;
			const int reason = SSL_get_error(tls.get(), done);
			if (reason != SSL_ERROR_WANT_READ && reason != SSL_ERROR_WANT_WRITE) return internet_security_failure;
			if (const auto error = wait(reason == SSL_ERROR_WANT_READ ? POLLIN : POLLOUT, connect_timeout)) return error;
		}
		const long verified = SSL_get_verify_result(tls.get());
		if (verified == X509_V_OK) return 0;
		if (verified == X509_V_ERR_HOSTNAME_MISMATCH) return security & security_ignore_cn ? 0 : internet_cn_invalid;
		if (verified == X509_V_ERR_CERT_HAS_EXPIRED || verified == X509_V_ERR_CERT_NOT_YET_VALID)
			return security & security_ignore_date ? 0 : internet_date_invalid;
		return security & security_ignore_unknown_ca ? 0 : internet_invalid_ca;
	}

	// Waits until a socket is ready: 0, or the error of a wait that took too long or that the program ended.
	uint32_t wait_for(int socket, short events, std::chrono::milliseconds timeout) const
	{
		pollfd ready[]{{socket, events, 0}, {cancellation ? cancellation->descriptor() : -1, POLLIN, 0}};
		const int found = ::poll(ready, 2, int(std::min<int64_t>(timeout.count(), INT32_MAX)));
		if (found > 0 && ready[1].revents) return internet_operation_cancelled;
		return found > 0 ? 0 : internet_timeout;
	}

	uint32_t wait(short events, std::chrono::milliseconds timeout) const { return wait_for(descriptor, events, timeout); }

	uint32_t send(std::string_view data)
	{
		while (!data.empty()) {
			const long sent = tls ? SSL_write(tls.get(), data.data(), int(std::min<size_t>(data.size(), 1 << 20)))
				: ::send(descriptor, data.data(), data.size(), MSG_NOSIGNAL);
			if (sent > 0) { data.remove_prefix(size_t(sent)); continue; }
			const bool again = tls ? SSL_get_error(tls.get(), int(sent)) == SSL_ERROR_WANT_WRITE || SSL_get_error(tls.get(), int(sent)) == SSL_ERROR_WANT_READ
				: errno == EAGAIN;
			if (!again) return internet_connection_reset;
			if (const auto error = wait(POLLOUT | POLLIN, receive_timeout)) return error;
		}
		return 0;
	}

	// More bytes from the connection into input; 0 and nothing added at the end of the stream.
	uint32_t receive()
	{
		char buffer[16384];
		for (;;) {
			const long got = tls ? SSL_read(tls.get(), buffer, sizeof buffer) : ::recv(descriptor, buffer, sizeof buffer, 0);
			if (got > 0) { input.append(buffer, size_t(got)); return 0; }
			if (tls) {
				const int reason = SSL_get_error(tls.get(), int(got));
				if (reason == SSL_ERROR_ZERO_RETURN || (reason == SSL_ERROR_SYSCALL && !got)) return 0;
				if (reason != SSL_ERROR_WANT_READ && reason != SSL_ERROR_WANT_WRITE) return internet_connection_aborted;
			} else if (!got) {
				return 0;
			} else if (errno != EAGAIN) {
				return internet_connection_reset;
			}
			if (const auto error = wait(POLLIN, receive_timeout)) return error;
		}
	}

	// The head of the answer; one that only says to go on, or that the answer will take a while, comes before it.
	uint32_t read_head()
	{
		do {
			headers.clear();
			if (const auto error = read_one_head()) return error;
		} while (status >= 100 && status < 200 && status != 101);
		if (!decompress) return 0;
		for (const auto &[name, value] : headers)
			if (lower(name) == "content-encoding") decoder = ContentDecoder::create(lower(value));
		// The two are about the body as it came, and the program sees it decoded.
		if (decoder)
			std::erase_if(headers, [](const auto &header) { return lower(header.first) == "content-encoding" || lower(header.first) == "content-length"; });
		return 0;
	}

	uint32_t read_one_head()
	{
		size_t end;
		while ((end = input.find("\r\n\r\n")) == input.npos) {
			const size_t before = input.size();
			if (const auto error = receive()) return error;
			if (input.size() == before || input.size() > (1 << 20)) return http_invalid_server_response;
		}
		const std::string head = input.substr(0, end);
		input.erase(0, end + 4);
		size_t line_end = head.find("\r\n");
		const std::string status_line = head.substr(0, line_end);
		const auto first = status_line.find(' ');
		if (first == status_line.npos || !status_line.starts_with("HTTP/")) return http_invalid_server_response;
		version = status_line.substr(0, first);
		const auto second = status_line.find(' ', first + 1);
		status = uint32_t(std::strtoul(status_line.substr(first + 1, second - first - 1).c_str(), nullptr, 10));
		status_text = second == status_line.npos ? std::string() : status_line.substr(second + 1);
		while (line_end != head.npos) {
			const size_t start = line_end + 2;
			line_end = head.find("\r\n", start);
			const std::string line = head.substr(start, line_end == head.npos ? head.npos : line_end - start);
			const auto colon = line.find(':');
			if (colon != line.npos) headers.emplace_back(trim(line.substr(0, colon)), trim(std::string_view(line).substr(colon + 1)));
		}
		framing = Framing::close;
		for (const auto &[name, value] : headers) {
			if (lower(name) == "transfer-encoding" && lower(value).find("chunked") != std::string::npos) framing = Framing::chunked;
			else if (lower(name) == "content-length" && framing != Framing::chunked) {
				framing = Framing::length;
				remaining = std::strtoull(value.c_str(), nullptr, 10);
			}
		}
		if (status == 204 || status == 304 || (status >= 100 && status < 200)) { framing = Framing::length; remaining = 0; }
		finished = framing == Framing::length && !remaining;
		return 0;
	}

	// The next bytes of the body as they came into body as they are read.
	bool deliver(std::string_view bytes)
	{
		if (decoder) return decoder->feed(bytes, body);
		body += bytes;
		return true;
	}

	// Decoded body bytes into body until there are at least wanted or the body ends.
	uint32_t fill(size_t wanted)
	{
		while (!finished && body.size() < wanted) {
			if (framing == Framing::length) {
				if (input.empty()) {
					if (const auto error = receive()) return error;
					if (input.empty()) return internet_connection_aborted;
				}
				const size_t taken = size_t(std::min<uint64_t>(remaining, input.size()));
				if (!deliver(std::string_view(input).substr(0, taken))) return http_invalid_server_response;
				input.erase(0, taken);
				remaining -= taken;
				finished = !remaining;
			} else if (framing == Framing::close) {
				const size_t before = input.size();
				if (const auto error = receive()) return error;
				if (input.size() == before) finished = true;
				if (!deliver(input)) return http_invalid_server_response;
				input.clear();
			} else if (remaining) {
				if (input.empty()) {
					if (const auto error = receive()) return error;
					if (input.empty()) return internet_connection_aborted;
				}
				const size_t taken = size_t(std::min<uint64_t>(remaining, input.size()));
				if (!deliver(std::string_view(input).substr(0, taken))) return http_invalid_server_response;
				input.erase(0, taken);
				remaining -= taken;
			} else {
				// A chunk ends with CRLF and is followed by its size line; the last one, of size zero, by the trailer.
				size_t end;
				while ((end = input.find("\r\n", input.starts_with("\r\n") ? 2 : 0)) == input.npos) {
					const size_t before = input.size();
					if (const auto error = receive()) return error;
					if (input.size() == before) return internet_connection_aborted;
				}
				const size_t start = input.starts_with("\r\n") ? 2 : 0;
				remaining = std::strtoull(input.substr(start, end - start).c_str(), nullptr, 16);
				input.erase(0, end + 2);
				if (!remaining) {
					while (input.find("\r\n") == input.npos) {
						const size_t before = input.size();
						if (const auto error = receive()) return error;
						if (input.size() == before) break;
					}
					finished = true;
				}
			}
		}
		return 0;
	}
};

// Which proxy a session or a request uses: a list as "http=proxy:80;https=proxy:81" or one "proxy:80" for all, and the hosts reached
// without it.
struct ProxySettings {
	std::string list, bypass;
};

std::vector<std::string> entries(const std::string &list)
{
	std::vector<std::string> found;
	for (size_t at = 0; at < list.size();) {
		const auto end = std::min(list.find_first_of("; \t,", at), list.size());
		if (end > at) found.push_back(lower(list.substr(at, end - at)));
		at = end + 1;
	}
	return found;
}

// Points a request at the proxy its settings choose, if any.
void choose_proxy(const ProxySettings &settings, Destination &to)
{
	const std::string host = lower(to.host), scheme = to.secure ? "https=" : "http=";
	for (const auto &pattern : entries(settings.bypass))
		if (pattern == "<local>" ? host.find('.') == host.npos : !::fnmatch(pattern.c_str(), host.c_str(), 0)) return;
	for (auto entry : entries(settings.list)) {
		if (entry.starts_with(scheme)) entry.erase(0, scheme.size());
		else if (entry.find('=') != entry.npos) continue;
		if (const auto prefix = entry.find("://"); prefix != entry.npos) entry.erase(0, prefix + 3);
		const auto colon = entry.rfind(':');
		to.proxy_host = entry.substr(0, colon);
		const auto port = colon == entry.npos ? 80 : std::strtoul(entry.c_str() + colon + 1, nullptr, 10);
		to.proxy_port = uint16_t(port && port < 65536 ? port : 80);
		return;
	}
}

struct InternetHandle : KernelObject {
	// INTERNET_HANDLE_TYPE_INTERNET, INTERNET_HANDLE_TYPE_CONNECT_HTTP and INTERNET_HANDLE_TYPE_HTTP_REQUEST.
	uint32_t type = 1;
	std::shared_ptr<InternetHandle> parent;
	std::string agent, host, verb, path, user, password, request_headers, referrer;
	uint16_t port = 80;
	uint32_t flags = 0, security = 0;
	std::chrono::milliseconds connect_timeout{60000}, receive_timeout{60000};
	std::unique_ptr<Exchange> exchange;
	std::string url;
	// A WinHTTP request between WinHttpSendRequest and the sending: its extra headers and the body gathered so far.
	std::string pending_headers, upload;
	uint64_t upload_total = 0;
	bool waiting = false;
	uint32_t redirect_policy = 1;
	// Whether a redirect from HTTPS to HTTP is refused.
	bool stays_secure = false;
	// WINHTTP_OPTION_DECOMPRESSION: gzip 1, deflate 2.
	uint32_t decompression = 0;
	// Of a session, or of a request that has its own.
	std::optional<ProxySettings> proxy;
	std::shared_ptr<Cancellation> cancellation = std::make_shared<Cancellation>();
	// WinHTTP's asynchronous mode (WINHTTP_FLAG_ASYNC): the status callback, the notifications it asked for and the context value it
	// receives. Children take the callback their parent had when they were made.
	bool async = false;
	uint64_t callback = 0, context = 0;
	// Without a callback nothing can tell a program how an operation ended: Windows then ends it before the call returns.
	bool tells() const { return async && callback; }
	uint32_t notifications = 0;
	// The key of a request that asks to become a WebSocket, and the WebSocket of a handle that is one, over its exchange's connection.
	std::string web_socket_key;
	std::unique_ptr<WebSocket> web_socket;
	bool receiving = false;
	// The operations of an asynchronous request that wait for the thread at work on it.
	using Work = std::function<void(ApiCall &)>;
	std::deque<Work> pending;
	bool working = false;
	// Set by WinHttpCloseHandle under the lock of the notifications: after it only HANDLE_CLOSING goes out.
	std::atomic<bool> closed = false;
};

// Splits a URL into scheme, host, port and the path with its query; false when it is not an http or https URL.
bool crack(std::string_view url, bool &secure, std::string &host, uint16_t &port, std::string &path, uint32_t &error)
{
	const auto scheme_end = url.find("://");
	if (scheme_end == url.npos) { error = internet_unrecognized_scheme; return false; }
	const auto scheme = lower(std::string(url.substr(0, scheme_end)));
	if (scheme != "http" && scheme != "https") { error = internet_unrecognized_scheme; return false; }
	secure = scheme == "https";
	url.remove_prefix(scheme_end + 3);
	const auto authority_end = url.find_first_of("/?#");
	std::string authority(url.substr(0, authority_end));
	path = authority_end == url.npos ? "/" : std::string(url.substr(authority_end));
	if (path.starts_with('?')) path.insert(0, "/");
	if (const auto fragment = path.find('#'); fragment != path.npos) path.erase(fragment);
	if (const auto at = authority.rfind('@'); at != authority.npos) authority.erase(0, at + 1);
	port = secure ? 443 : 80;
	// A port follows the last colon, outside the brackets of an IPv6 address.
	const auto colon = authority.rfind(':'), bracket = authority.find(']');
	if (colon != authority.npos && (bracket == authority.npos ? authority.find(':') == colon : colon > bracket)) {
		const auto number = std::strtoul(authority.substr(colon + 1).c_str(), nullptr, 10);
		if (!number || number > 65535) { error = internet_invalid_url; return false; }
		port = uint16_t(number);
		authority.erase(colon);
	}
	if (authority.starts_with('[') && authority.ends_with(']')) authority = authority.substr(1, authority.size() - 2);
	host = authority;
	if (host.empty()) { error = internet_invalid_url; return false; }
	return true;
}

// A path without its "." and ".." parts (RFC 3986, section 5.2.4); a query after it stays as it is.
std::string plain_path(std::string from)
{
	const std::string query = from.substr(std::min(from.find('?'), from.size()));
	from.erase(from.size() - query.size());
	std::string path;
	for (size_t at = 0; at < from.size();) {
		const auto end = std::min(from.find('/', at + 1), from.size());
		const auto part = from.substr(at, end - at);
		if (part == "/..")
			path.erase(std::min(path.rfind('/'), path.size()));
		if (part != "/.." && part != "/.")
			path += part;
		else if (end == from.size())
			path += '/';
		at = end;
	}
	return path + query;
}

// Points a request at what a Location names, which may be relative to the address it was sent to (RFC 3986, section 5.2).
uint32_t follow(InternetHandle &request, std::string location)
{
	location.erase(std::min(location.find('#'), location.size()));
	bool secure = request.flags & flag_secure;
	if (location.starts_with("//"))
		location.insert(0, secure ? "https:" : "http:");
	if (const auto scheme = location.find("://"); scheme != location.npos && location.find_first_of("/?") > scheme) {
		std::string host, path;
		uint16_t port;
		uint32_t error;
		if (!crack(location, secure, host, port, path, error) || (request.stays_secure && (request.flags & flag_secure) && !secure))
			return http_redirect_failed;
		request.host = host;
		request.port = port;
		request.path = plain_path(path);
		request.flags = secure ? request.flags | flag_secure : request.flags & ~flag_secure;
		return 0;
	}
	const std::string base = request.path.substr(0, request.path.find('?'));
	if (location.empty() || location.starts_with('?'))
		location.insert(0, base);
	else if (!location.starts_with('/'))
		location.insert(0, base.substr(0, base.rfind('/') + 1));
	request.path = plain_path(location);
	return 0;
}

// Text a guest passed with an explicit length, or up to its terminator when the length is -1.
std::string counted(ApiCall &call, uint64_t address, uint32_t length, bool wide)
{
	if (!address) return {};
	if (length == UINT32_MAX || !length) return wide ? to_utf8(call.wide(address, 1 << 20)) : call.narrow(address, 1 << 20);
	if (!wide) {
		const auto bytes = call.read(address, length);
		return std::string(bytes.begin(), bytes.end());
	}
	const auto bytes = call.read(address, size_t(length) * 2);
	std::u16string text(length, u'\0');
	std::memcpy(text.data(), bytes.data(), bytes.size());
	return to_utf8(text);
}

}

// WinINet's synchronous HTTP client: sessions, connections and requests are handles, and a request is made, its response head read and
// its body streamed on a host thread while the guest thread that asked waits and the others run on.
void register_wininet_api(ApiRegistry &registry, KernelContext &context)
{
	auto &objects = context.objects;
	auto &threads = context.threads;
	const auto handle_of = [&objects](uint64_t handle, uint32_t type) -> std::shared_ptr<InternetHandle> {
		auto found = objects.object_as<InternetHandle>(handle);
		return found && (!type || found->type == type) ? found : nullptr;
	};
	const auto fail_handle = [&objects](ApiCall &call, uint64_t handle) {
		call.fail(objects.object_as<InternetHandle>(handle) ? internet_incorrect_handle_type : error_invalid_handle);
	};
	const auto add = [&objects](ApiCall &call, std::shared_ptr<InternetHandle> handle) {
		const auto made = objects.add_object(handle);
		if (made.status) { call.fail(8); return; }
		call.ret(made.value);
	};
	// Runs network work on a host thread; the calling guest thread waits for it and the other guest threads run meanwhile.
	const auto offload = [&threads](std::function<uint32_t()> work) {
		auto result = std::async(std::launch::async, std::move(work));
		HostWait waiting;
		threads.block([&] { return result.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }, std::nullopt);
		return result.get();
	};

	const auto open = [add](ApiCall &call, bool wide) {
		auto session = std::make_shared<InternetHandle>();
		session->agent = call[0] ? (wide ? to_utf8(call.wide(call[0])) : call.narrow(call[0])) : std::string();
		session->flags = call.u32(4);
		add(call, session);
	};
	registry.add("InternetOpenW", 5, [open](ApiCall &call) { open(call, true); });
	registry.add("InternetOpenA", 5, [open](ApiCall &call) { open(call, false); });

	const auto connect = [handle_of, fail_handle, add](ApiCall &call, bool wide) {
		const auto session = handle_of(call[0], 1);
		if (!session) { fail_handle(call, call[0]); return; }
		const auto text = [&](size_t index) { return call[index] ? (wide ? to_utf8(call.wide(call[index])) : call.narrow(call[index])) : std::string(); };
		// INTERNET_SERVICE_HTTP is the only service this client speaks.
		if (call.u32(5) != 3 || !call[1]) { call.fail(error_invalid_parameter); return; }
		auto connection = std::make_shared<InternetHandle>();
		connection->type = 3;
		connection->parent = session;
		connection->host = text(1);
		connection->port = uint16_t(call.u32(2));
		connection->user = text(3);
		connection->password = text(4);
		connection->flags = call.u32(6);
		connection->connect_timeout = session->connect_timeout;
		connection->receive_timeout = session->receive_timeout;
		add(call, connection);
	};
	registry.add("InternetConnectW", 8, [connect](ApiCall &call) { connect(call, true); });
	registry.add("InternetConnectA", 8, [connect](ApiCall &call) { connect(call, false); });

	const auto open_request = [handle_of, fail_handle, add](ApiCall &call, bool wide) {
		const auto connection = handle_of(call[0], 3);
		if (!connection) { fail_handle(call, call[0]); return; }
		const auto text = [&](uint64_t address) { return address ? (wide ? to_utf8(call.wide(address)) : call.narrow(address)) : std::string(); };
		auto request = std::make_shared<InternetHandle>();
		request->type = 13;
		request->parent = connection;
		request->host = connection->host;
		request->verb = call[1] ? text(call[1]) : "GET";
		request->path = call[2] ? text(call[2]) : "/";
		if (!request->path.starts_with('/')) request->path.insert(0, "/");
		request->referrer = text(call[4]);
		request->flags = call.u32(6);
		request->security = request->flags & flag_secure ? security_secure : 0;
		if (request->flags & flag_ignore_cn) request->security |= security_ignore_cn;
		if (request->flags & flag_ignore_date) request->security |= security_ignore_date;
		request->port = connection->port ? connection->port : request->flags & flag_secure ? 443 : 80;
		request->connect_timeout = connection->connect_timeout;
		request->receive_timeout = connection->receive_timeout;
		// The accept types are a null-terminated array of strings.
		std::string accept;
		for (uint64_t at = call[5]; at && accept.size() < 4096; at += call.pointer_width()) {
			const auto entry = call.load_pointer(at);
			if (!entry) break;
			accept += (accept.empty() ? "" : ", ") + text(entry);
		}
		if (!accept.empty()) request->request_headers += "Accept: " + accept + "\r\n";
		add(call, request);
	};
	registry.add("HttpOpenRequestW", 8, [open_request](ApiCall &call) { open_request(call, true); });
	registry.add("HttpOpenRequestA", 8, [open_request](ApiCall &call) { open_request(call, false); });

	// Adds header lines, replacing a header of the same name when HTTP_ADDREQ_FLAG_REPLACE asks for it.
	const auto add_headers = [](InternetHandle &request, const std::string &text, uint32_t modifiers) {
		size_t start = 0;
		while (start < text.size()) {
			auto end = text.find("\r\n", start);
			if (end == text.npos) end = text.find('\n', start);
			const std::string line = trim(text.substr(start, end == text.npos ? text.npos : end - start));
			start = end == text.npos ? text.size() : text.find('\n', end) + 1;
			const auto colon = line.find(':');
			if (colon == line.npos) continue;
			const auto name = lower(trim(line.substr(0, colon)));
			std::string kept;
			bool present = false;
			for (size_t at = 0; at < request.request_headers.size();) {
				const auto next = request.request_headers.find("\r\n", at);
				const auto existing = request.request_headers.substr(at, next - at);
				const auto existing_colon = existing.find(':');
				const bool same = existing_colon != existing.npos && lower(trim(existing.substr(0, existing_colon))) == name;
				present |= same;
				if (!same || !(modifiers & 0x80000000U)) kept += existing + "\r\n";
				at = next + 2;
			}
			// HTTP_ADDREQ_FLAG_ADD_IF_NEW leaves a header that is already there.
			if (present && (modifiers & 0x10000000U)) continue;
			request.request_headers = kept;
			if (!trim(line.substr(colon + 1)).empty()) request.request_headers += line + "\r\n";
		}
	};
	const auto add_request_headers = [handle_of, fail_handle, add_headers](ApiCall &call, bool wide) {
		const auto request = handle_of(call[0], 13);
		if (!request) { fail_handle(call, call[0]); return; }
		add_headers(*request, counted(call, call[1], call.u32(2), wide), call.u32(3));
		call.ret(1);
	};
	registry.add("HttpAddRequestHeadersW", 4, [add_request_headers](ApiCall &call) { add_request_headers(call, true); });
	registry.add("HttpAddRequestHeadersA", 4, [add_request_headers](ApiCall &call) { add_request_headers(call, false); });

	// Sends the request and reads the response head, following redirects for a GET or HEAD unless the request said not to.
	const auto perform = [offload](InternetHandle &request, const std::string &extra, const std::string &body) -> uint32_t {
		const std::string agent = request.parent && request.parent->parent ? request.parent->parent->agent : std::string();
		for (int redirects = 0;; ++redirects) {
			const bool secure = request.flags & flag_secure;
			Destination to;
			to.host = request.host;
			to.port = request.port;
			to.secure = secure;
			to.security = request.security;
			const auto *session = request.parent && request.parent->parent ? request.parent->parent.get() : nullptr;
			if (request.proxy) choose_proxy(*request.proxy, to);
			else if (session && session->proxy) choose_proxy(*session->proxy, to);
			std::string server = request.host;
			if (request.port != (secure ? 443 : 80)) server += ":" + std::to_string(request.port);
			std::string lines = request.request_headers + extra;
			if (!extra.empty() && !extra.ends_with("\r\n")) lines += "\r\n";
			const auto has = [&lines](std::string_view name) { return ("\r\n" + lower(lines)).find("\r\n" + std::string(name) + ":") != std::string::npos; };
			// Credentials for the proxy go to it with the demand for a tunnel, and not through it.
			if (!to.proxy_host.empty() && secure && has("proxy-authorization")) {
				const auto start = lower("\r\n" + lines).find("\r\nproxy-authorization:");
				const auto end = lines.find("\r\n", start) + 2;
				to.proxy_lines = lines.substr(start, end - start);
				lines.erase(start, end - start);
			}
			// A proxy is told the whole address, except inside a tunnel.
			std::string head = request.verb + " " + (!to.proxy_host.empty() && !secure ? "http://" + server : std::string()) + request.path + " HTTP/1.1\r\n";
			// A Host or User-Agent header added to the request takes the place of the client's own.
			if (!has("host")) head += "Host: " + server + "\r\n";
			if (!agent.empty() && !has("user-agent")) head += "User-Agent: " + agent + "\r\n";
			if (!request.referrer.empty()) head += "Referer: " + request.referrer + "\r\n";
			if (request.decompression && !has("accept-encoding"))
				head += request.decompression == 1 ? "Accept-Encoding: gzip\r\n" : request.decompression == 2 ? "Accept-Encoding: deflate\r\n" : "Accept-Encoding: gzip, deflate\r\n";
			head += lines;
			if (!body.empty() || request.verb == "POST" || request.verb == "PUT") head += "Content-Length: " + std::to_string(body.size()) + "\r\n";
			head += "\r\n";
			auto exchange = std::make_unique<Exchange>();
			exchange->connect_timeout = request.connect_timeout;
			exchange->receive_timeout = request.receive_timeout;
			exchange->cancellation = request.cancellation;
			exchange->decompress = request.decompression != 0;
			auto *raw = exchange.get();
			const uint32_t error = offload([raw, to, head, body] { return raw->request(to, head + body); });
			if (tracing())
				std::fprintf(stderr, "raven: wininet %s %s://%s:%u%s -> %u (error %u)\n", request.verb.c_str(), secure ? "https" : "http",
					request.host.c_str(), unsigned(request.port), request.path.c_str(), raw->status, error);
			if (tracing())
				std::fprintf(stderr, "raven: wininet request head:\n%s", head.c_str());
			if (error) return error;
			// The answer to HEAD has the head of a GET, and no body whatever its length says.
			if (request.verb == "HEAD") exchange->finished = true;
			request.exchange = std::move(exchange);
			const auto status = request.exchange->status;
			const bool redirect = status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
			if (!redirect || (request.flags & flag_no_auto_redirect) || (request.verb != "GET" && request.verb != "HEAD")) return 0;
			std::string location;
			for (const auto &[name, value] : request.exchange->headers)
				if (lower(name) == "location") location = value;
			if (location.empty() || redirects >= 10) return redirects >= 10 ? http_redirect_failed : 0;
			if (const auto refused = follow(request, location)) return refused;
		}
	};
	const auto send_request = [handle_of, fail_handle, perform](ApiCall &call, bool wide) {
		const auto request = handle_of(call[0], 13);
		if (!request) { fail_handle(call, call[0]); return; }
		const std::string extra = counted(call, call[1], call.u32(2), wide);
		std::string body;
		if (call[3] && call.u32(4)) {
			const auto bytes = call.read(call[3], call.u32(4));
			body.assign(bytes.begin(), bytes.end());
		}
		if (const auto error = perform(*request, extra, body)) { call.fail(error); return; }
		call.ret(1);
	};
	registry.add("HttpSendRequestW", 5, [send_request](ApiCall &call) { send_request(call, true); });
	registry.add("HttpSendRequestA", 5, [send_request](ApiCall &call) { send_request(call, false); });

	const auto open_url = [handle_of, fail_handle, add_headers, perform, &objects](ApiCall &call, bool wide) {
		const auto session = handle_of(call[0], 1);
		if (!session) { fail_handle(call, call[0]); return; }
		const std::string url = call[1] ? (wide ? to_utf8(call.wide(call[1])) : call.narrow(call[1])) : std::string();
		auto connection = std::make_shared<InternetHandle>();
		connection->type = 3;
		connection->parent = session;
		auto request = std::make_shared<InternetHandle>();
		request->type = 13;
		request->parent = connection;
		request->verb = "GET";
		request->url = url;
		request->flags = call.u32(4);
		bool secure;
		uint32_t error;
		if (!crack(url, secure, request->host, request->port, request->path, error)) { call.fail(error); return; }
		if (secure) request->flags |= flag_secure;
		request->security = (secure ? security_secure : 0) | (request->flags & flag_ignore_cn ? security_ignore_cn : 0) |
			(request->flags & flag_ignore_date ? security_ignore_date : 0);
		connection->host = request->host;
		connection->port = request->port;
		request->connect_timeout = session->connect_timeout;
		request->receive_timeout = session->receive_timeout;
		add_headers(*request, counted(call, call[2], call.u32(3), wide), 0);
		if (const auto failed = perform(*request, {}, {})) { call.fail(failed); return; }
		const auto made = objects.add_object(request);
		if (made.status) { call.fail(8); return; }
		call.ret(made.value);
	};
	registry.add("InternetOpenUrlW", 6, [open_url](ApiCall &call) { open_url(call, true); });
	registry.add("InternetOpenUrlA", 6, [open_url](ApiCall &call) { open_url(call, false); });

	registry.add("InternetReadFile", 4, [handle_of, fail_handle, offload](ApiCall &call) {
		const auto request = handle_of(call[0], 13);
		if (!request) { fail_handle(call, call[0]); return; }
		if (!call[3]) { call.fail(error_invalid_parameter); return; }
		const uint32_t wanted = call.u32(2);
		if (!request->exchange) { call.store<uint32_t>(call[3], 0); call.fail(12019); return; }
		auto *exchange = request->exchange.get();
		if (exchange->body.size() < wanted && !exchange->finished)
			if (const auto error = offload([exchange, wanted] { return exchange->fill(wanted); }); error && exchange->body.empty()) {
				call.store<uint32_t>(call[3], 0);
				call.fail(error);
				return;
			}
		const size_t taken = std::min<size_t>(wanted, exchange->body.size());
		if (taken) call.write(call[1], std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(exchange->body.data()), taken));
		exchange->body.erase(0, taken);
		call.store<uint32_t>(call[3], uint32_t(taken));
		call.ret(1);
	});
	registry.add("InternetQueryDataAvailable", 4, [handle_of, fail_handle, offload](ApiCall &call) {
		const auto request = handle_of(call[0], 13);
		if (!request || !request->exchange) { fail_handle(call, call[0]); return; }
		auto *exchange = request->exchange.get();
		if (exchange->body.empty() && !exchange->finished)
			if (const auto error = offload([exchange] { return exchange->fill(1); }); error && exchange->body.empty()) { call.fail(error); return; }
		if (call[1]) call.store<uint32_t>(call[1], uint32_t(std::min<size_t>(exchange->body.size(), UINT32_MAX)));
		call.ret(1);
	});

	// HTTP_QUERY_* levels by header name; the status line parts and the raw head are answered apart.
	static const std::pair<uint32_t, const char *> names[] = {{0, "mime-version"}, {1, "content-type"}, {2, "content-transfer-encoding"},
		{3, "content-id"}, {4, "content-description"}, {5, "content-length"}, {6, "content-language"}, {7, "allow"}, {8, "public"}, {9, "date"},
		{10, "expires"}, {11, "last-modified"}, {12, "message-id"}, {13, "uri"}, {14, "derived-from"}, {15, "cost"}, {16, "link"},
		{17, "pragma"}, {23, "connection"}, {24, "accept"}, {25, "accept-charset"}, {26, "accept-encoding"}, {27, "accept-language"},
		{28, "authorization"}, {29, "content-encoding"}, {30, "forwarded"}, {31, "from"}, {32, "if-modified-since"}, {33, "location"},
		{34, "orig-uri"}, {35, "referer"}, {36, "retry-after"}, {37, "server"}, {38, "title"}, {39, "user-agent"}, {40, "www-authenticate"},
		{41, "proxy-authenticate"}, {42, "accept-ranges"}, {43, "set-cookie"}, {44, "cookie"}, {46, "refresh"}, {47, "content-disposition"},
		{48, "age"}, {49, "cache-control"}, {50, "content-base"}, {51, "content-location"}, {52, "content-md5"}, {53, "content-range"},
		{54, "etag"}, {55, "host"}, {56, "if-match"}, {57, "if-none-match"}, {58, "if-range"}, {59, "if-unmodified-since"},
		{60, "max-forwards"}, {61, "proxy-authorization"}, {62, "range"}, {63, "transfer-encoding"}, {64, "upgrade"}, {65, "vary"},
		{66, "via"}, {67, "warning"}, {68, "expect"}, {69, "proxy-connection"}, {70, "unless-modified-since"}};
	// WinHTTP passes the custom header name apart, so its buffer, length and index come one argument later than WinINet's.
	const auto answer_header = [](ApiCall &call, std::shared_ptr<InternetHandle> request, bool wide, uint64_t custom, size_t first) {
		const uint64_t buffer = call[first], length = call[first + 1], index_at = call[first + 2];
		if (!length) { call.fail(error_invalid_parameter); return; }
		const uint32_t level = call.u32(1) & ~query_modifiers, modifiers = call.u32(1) & query_modifiers;
		if ((modifiers & query_flag_request) || !request->exchange) { call.fail(http_header_not_found); return; }
		const auto &exchange = *request->exchange;
		const uint32_t index = index_at ? call.load<uint32_t>(index_at) : 0;
		std::optional<std::string> answer;
		if (level == 19) answer = std::to_string(exchange.status);
		else if (level == 20) answer = exchange.status_text;
		else if (level == 18) answer = exchange.version;
		else if (level == 21 || level == 22) {
			// The raw head: lines separated by nulls and ended by two, or the lines as they came with CRLF.
			std::string text = exchange.version + " " + std::to_string(exchange.status) + (exchange.status_text.empty() ? "" : " " + exchange.status_text);
			const std::string separator = level == 22 ? "\r\n" : std::string(1, '\0');
			text += separator;
			for (const auto &[name, value] : exchange.headers) text += name + ": " + value + separator;
			text += separator;
			answer = text;
		} else {
			std::string wanted;
			if (level == 65535 && custom) wanted = lower(wide ? to_utf8(call.wide(custom)) : call.narrow(custom));
			for (const auto &[id, name] : names)
				if (id == level) wanted = name;
			if (wanted.empty()) { call.fail(http_header_not_found); return; }
			uint32_t seen = 0;
			for (const auto &[name, value] : exchange.headers)
				if (lower(name) == wanted && seen++ == index) { answer = value; break; }
		}
		if (!answer) { call.fail(http_header_not_found); return; }
		const uint32_t capacity = call.load<uint32_t>(length);
		if (modifiers & query_flag_number) {
			if (capacity < 4 || !buffer) { call.store<uint32_t>(length, 4); call.fail(error_insufficient_buffer); return; }
			call.store<uint32_t>(buffer, uint32_t(std::strtoul(answer->c_str(), nullptr, 10)));
			call.store<uint32_t>(length, 4);
		} else if (call.u32(1) & query_flag_number64) {
			if (capacity < 8 || !buffer) { call.store<uint32_t>(length, 8); call.fail(error_insufficient_buffer); return; }
			call.store<uint64_t>(buffer, std::strtoull(answer->c_str(), nullptr, 10));
			call.store<uint32_t>(length, 8);
		} else if (wide) {
			const auto text = from_utf8(*answer);
			const size_t bytes = text.size() * 2;
			if (!buffer || capacity < bytes + 2) { call.store<uint32_t>(length, uint32_t(bytes + 2)); call.fail(error_insufficient_buffer); return; }
			std::vector<uint8_t> out(bytes + 2, 0);
			std::memcpy(out.data(), text.data(), bytes);
			call.write(buffer, out);
			call.store<uint32_t>(length, uint32_t(bytes));
		} else {
			if (!buffer || capacity < answer->size() + 1) { call.store<uint32_t>(length, uint32_t(answer->size() + 1)); call.fail(error_insufficient_buffer); return; }
			std::vector<uint8_t> out(answer->begin(), answer->end());
			out.push_back(0);
			call.write(buffer, out);
			call.store<uint32_t>(length, uint32_t(answer->size()));
		}
		if (index_at) call.store<uint32_t>(index_at, index + 1);
		call.ret(1);
	};
	const auto query_info = [handle_of, fail_handle, answer_header](ApiCall &call, bool wide) {
		const auto request = handle_of(call[0], 13);
		if (!request) { fail_handle(call, call[0]); return; }
		answer_header(call, request, wide, call[2], 2);
	};
	registry.add("HttpQueryInfoW", 5, [query_info](ApiCall &call) { query_info(call, true); });
	registry.add("HttpQueryInfoA", 5, [query_info](ApiCall &call) { query_info(call, false); });

	registry.add("InternetCloseHandle", 1, [&objects](ApiCall &call) {
		if (!objects.object_as<InternetHandle>(call[0])) { call.fail(error_invalid_handle); return; }
		objects.close(call[0]);
		call.ret(1);
	});
	// Timeouts and security flags are kept; other options are accepted and change nothing in this client.
	const auto set_option = [handle_of](ApiCall &call) {
		const uint32_t option = call.u32(1);
		const auto handle = call[0] ? handle_of(call[0], 0) : nullptr;
		if (call[0] && !handle) { call.fail(error_invalid_handle); return; }
		const uint32_t value = call[2] && call.u32(3) >= 4 ? call.load<uint32_t>(call[2]) : 0;
		if (handle) {
			if (option == 2) handle->connect_timeout = std::chrono::milliseconds(value);
			else if (option == 6) handle->receive_timeout = std::chrono::milliseconds(value);
			else if (option == 31) handle->security = value;
		}
		call.ret(1);
	};
	registry.add("InternetSetOptionW", 4, set_option);
	registry.add("InternetSetOptionA", 4, set_option);
	const auto query_option = [handle_of](ApiCall &call, bool wide) {
		const auto handle = call[0] ? handle_of(call[0], 0) : nullptr;
		const uint32_t option = call.u32(1);
		if (!call[3]) { call.fail(error_invalid_parameter); return; }
		const uint32_t capacity = call.load<uint32_t>(call[3]);
		std::optional<uint32_t> number;
		if (handle && option == 9) number = handle->type;
		else if (handle && option == 2) number = uint32_t(handle->connect_timeout.count());
		else if (handle && (option == 5 || option == 6)) number = uint32_t(handle->receive_timeout.count());
		else if (handle && option == 31) number = handle->security;
		if (number) {
			if (capacity < 4 || !call[2]) { call.store<uint32_t>(call[3], 4); call.fail(error_insufficient_buffer); return; }
			call.store<uint32_t>(call[2], *number);
			call.store<uint32_t>(call[3], 4);
			call.ret(1);
			return;
		}
		if (handle && option == 34 && handle->type == 13) {
			const bool secure = handle->flags & flag_secure;
			const std::string url = (secure ? "https://" : "http://") + handle->host +
				(handle->port != (secure ? 443 : 80) ? ":" + std::to_string(handle->port) : std::string()) + handle->path;
			const auto text = from_utf8(url);
			const size_t bytes = wide ? text.size() * 2 + 2 : url.size() + 1;
			if (capacity < bytes || !call[2]) { call.store<uint32_t>(call[3], uint32_t(bytes)); call.fail(error_insufficient_buffer); return; }
			if (wide) call.put_wide(call[2], text, text.size() + 1);
			else call.put_narrow(call[2], url, url.size() + 1);
			call.store<uint32_t>(call[3], uint32_t(bytes - (wide ? 2 : 1)));
			call.ret(1);
			return;
		}
		call.fail(handle || !call[0] ? internet_invalid_option : error_invalid_handle);
	};
	registry.add("InternetQueryOptionW", 4, [query_option](ApiCall &call) { query_option(call, true); });
	registry.add("InternetQueryOptionA", 4, [query_option](ApiCall &call) { query_option(call, false); });
	// No callback is ever made: every request completes before its call returns.
	registry.add("InternetSetStatusCallbackW", 2, [](ApiCall &call) { call.ret(0); });
	registry.add("InternetSetStatusCallbackA", 2, [](ApiCall &call) { call.ret(0); });
	registry.add("InternetSetStatusCallback", 2, [](ApiCall &call) { call.ret(0); });
	// INTERNET_CONNECTION_LAN: the host network is used directly.
	registry.add("InternetGetConnectedState", 2, [](ApiCall &call) {
		if (call[0]) call.store<uint32_t>(call[0], 2);
		call.ret(1);
	});
	const auto last_response = [](ApiCall &call) {
		if (call[0]) call.store<uint32_t>(call[0], 0);
		if (call[2]) call.store<uint32_t>(call[2], 0);
		call.ret(1);
	};
	registry.add("InternetGetLastResponseInfoW", 3, last_response);
	registry.add("InternetGetLastResponseInfoA", 3, last_response);

	// WinHTTP: the same client behind the session, connection and request handles of its own API, which is wide only and synchronous. A
	// request is sent when its body is complete: at once when WinHttpSendRequest has it all, at WinHttpReceiveResponse when the rest
	// comes through WinHttpWriteData. A call that succeeds clears the thread's last error, which programs read after every call and report
	// once a later step fails.
	const auto winhttp = [&registry](std::string_view name, uint32_t arguments, ApiHandler handler) {
		registry.add(name, arguments, [handler = std::move(handler)](ApiCall &call) {
			call.set_last_error(0);
			handler(call);
		});
	};
	// In the asynchronous mode a call that needs the server returns TRUE at once and its operation goes on in another thread of the
	// program (below), which makes the notification at its end with the information a program reads in it. A failure is reported as
	// WINHTTP_CALLBACK_STATUS_REQUEST_ERROR with the API that failed.
	// Windows may send a notification inside a callback of the same request or later from another thread. A notification made while
	// the thread is in a callback for the same handle waits until that callback returns: a reader that reads again from its
	// READ_COMPLETE or DATA_AVAILABLE would otherwise nest one callback a chunk, past what a stack holds. One for another handle is
	// sent at once. HANDLE_CLOSING is the last notification for its handle, so it also waits for the callback another thread is in
	// for that handle. Information a notification carries is copied to guest scratch memory for its callback.
	struct Notification {
		uint64_t callback;
		std::array<uint64_t, 5> arguments;
		std::vector<uint8_t> information;
	};
	struct Notifications {
		std::mutex lock;
		// The notifications that wait for the callback a thread is in, by thread and handle.
		std::map<std::pair<uint32_t, uint64_t>, std::deque<Notification>> inside;
		// For HANDLE_CLOSING, the queue of a callback another thread is in for the same handle. The caller holds the lock.
		std::deque<Notification> *closing_behind(uint32_t thread, const Notification &notification)
		{
			if (notification.arguments[2] == 0x00000800U)
				for (auto &[key, waiting] : inside)
					if (key.first != thread && key.second == notification.arguments[0])
						return &waiting;
			return nullptr;
		}
	};
	const auto notifying = std::make_shared<Notifications>();
	const auto send = [&context, notifying](const InternetHandle &handle, Notification notification) {
		const std::pair key(context.threads.current_id(), notification.arguments[0]);
		{
			std::scoped_lock lock(notifying->lock);
			// A call that another thread was still in when the handle closed ends without a notification: HANDLE_CLOSING was the last.
			if (handle.closed && notification.arguments[2] != 0x00000800U)
				return;
			if (const auto other = notifying->closing_behind(key.first, notification)) {
				other->push_back(std::move(notification));
				return;
			}
			if (const auto [entry, fresh] = notifying->inside.try_emplace(key); !fresh) {
				entry->second.push_back(std::move(notification));
				return;
			}
		}
		uint64_t block = 0;
		try {
			for (;;) {
				block = notification.information.empty() ? 0 : context.allocator.allocate(notification.information.size());
				if (block) {
					context.process.write_memory(block, notification.information);
					notification.arguments[3] = block;
				}
				const auto result = context.call(notification.callback, notification.arguments);
				if (block)
					context.allocator.release(std::exchange(block, 0));
				if (result.stop != NativeStop::returned)
					throw result;
				std::scoped_lock lock(notifying->lock);
				auto &waiting = notifying->inside[key];
				if (!waiting.empty())
					if (const auto other = notifying->closing_behind(key.first, waiting.front())) {
						other->push_back(std::move(waiting.front()));
						waiting.pop_front();
					}
				if (waiting.empty()) {
					notifying->inside.erase(key);
					return;
				}
				notification = std::move(waiting.front());
				waiting.pop_front();
			}
		} catch (...) {
			// shortcut: a thread that leaves a callback without a return (ExitThread, TerminateThread, a fault) drops the notifications that
			// wait for it, also a HANDLE_CLOSING from another thread; give them to another thread when a program waits for one.
			if (block)
				context.allocator.release(block);
			std::scoped_lock lock(notifying->lock);
			notifying->inside.erase(key);
			throw;
		}
	};
	const auto deliver = [send](InternetHandle &handle, uint64_t value, uint32_t status, uint64_t information, uint64_t length) {
		if (handle.async && handle.callback && (handle.notifications & status))
			send(handle, {handle.callback, {value, handle.context, status, information, length}, {}});
	};
	const auto notify = [send](ApiCall &, InternetHandle &handle, uint64_t value, uint32_t status, std::span<const uint8_t> information) {
		if (handle.async && handle.callback && (handle.notifications & status))
			send(handle, {handle.callback, {value, handle.context, status, 0, information.size()}, {information.begin(), information.end()}});
	};
	const auto word = [](uint64_t value, size_t width) {
		std::vector<uint8_t> bytes(width);
		std::memcpy(bytes.data(), &value, width);
		return bytes;
	};
	// WINHTTP_ASYNC_RESULT: the API that failed (API_RECEIVE_RESPONSE 1 to API_SEND_REQUEST 5) and its error.
	const auto report = [notify](ApiCall &call, InternetHandle &request, uint64_t value, uint32_t api, uint32_t error) {
		std::vector<uint8_t> result(call.pointer_width() * 2);
		std::memcpy(result.data(), &api, 4);
		std::memcpy(result.data() + call.pointer_width(), &error, 4);
		notify(call, request, value, 0x00200000U, result);
	};
	// Work for another thread of the program, whose routine is one of the runtime's functions.
	struct Works {
		std::mutex lock;
		std::map<uint32_t, InternetHandle::Work> waiting;
		uint32_t last = 0;
	};
	const auto works = std::make_shared<Works>();
	registry.add("RavenInternetWork", 1, [works](ApiCall &call) {
		std::unique_lock lock(works->lock);
		const auto found = works->waiting.extract(call.u32(0));
		lock.unlock();
		call.ret(0);
		if (found)
			found.mapped()(call);
	});
	const auto run_later = [&registry, &context, works](ApiCall &call, InternetHandle::Work work) {
		std::unique_lock lock(works->lock);
		const uint32_t id = ++works->last;
		works->waiting.emplace(id, std::move(work));
		lock.unlock();
		auto start = call.with({context.modules.resolve(PEImport{"ravenhost.dll", "RavenInternetWork", 0, false, 0}), id, 0});
		registry.handler("QueueUserWorkItem")(start);
		if (start.result)
			return true;
		lock.lock();
		works->waiting.erase(id);
		return false;
	};
	// The operations of a request take place one after the other, in the order of their calls: one thread does all that are waiting, also
	// those its callbacks ask for.
	const auto work_off = [works](ApiCall &call, InternetHandle &request) {
		for (;;) {
			std::unique_lock lock(works->lock);
			if (request.pending.empty()) {
				request.working = false;
				return;
			}
			const auto work = std::move(request.pending.front());
			request.pending.pop_front();
			lock.unlock();
			try {
				work(call);
			} catch (...) {
				// The thread left a callback without a return: the next call finds another one for what still waits.
				lock.lock();
				request.working = false;
				throw;
			}
		}
	};
	// Whether what a call finds in the request is what its last operation left.
	const auto settled = [works](const InternetHandle &request) {
		std::scoped_lock lock(works->lock);
		return !request.working;
	};
	// Does an operation, which answers its error and notifies its end: within the call, or later when a callback can tell the program.
	const auto operate = [works, run_later, work_off, report](ApiCall &call, const std::shared_ptr<InternetHandle> &request, uint32_t api,
		std::function<uint32_t(ApiCall &)> operation) {
		if (!request->tells()) {
			if (const auto error = operation(call)) call.fail(error);
			else call.ret(1);
			return;
		}
		std::unique_lock lock(works->lock);
		request->pending.push_back([request, report, api, value = call[0], operation = std::move(operation)](ApiCall &inner) {
			if (request->closed)
				return;
			if (const auto error = operation(inner))
				report(inner, *request, value, api, error);
		});
		const bool working = std::exchange(request->working, true);
		lock.unlock();
		if (working || run_later(call, [request, work_off](ApiCall &inner) { work_off(inner, *request); })) {
			call.ret(1);
			return;
		}
		lock.lock();
		request->pending.clear();
		request->working = false;
		call.fail(8);
	};
	winhttp("WinHttpOpen", 5, [add](ApiCall &call) {
		auto session = std::make_shared<InternetHandle>();
		session->agent = call[0] ? to_utf8(call.wide(call[0])) : std::string();
		session->flags = call.u32(4);
		session->async = session->flags & 0x10000000U;
		// WINHTTP_ACCESS_TYPE_NAMED_PROXY.
		if (call.u32(1) == 3 && call[2])
			session->proxy = ProxySettings{to_utf8(call.wide(call[2])), call[3] ? to_utf8(call.wide(call[3])) : std::string()};
		add(call, session);
	});
	winhttp("WinHttpConnect", 4, [handle_of, fail_handle, add](ApiCall &call) {
		const auto session = handle_of(call[0], 1);
		if (!session) { fail_handle(call, call[0]); return; }
		if (!call[1]) { call.fail(error_invalid_parameter); return; }
		auto connection = std::make_shared<InternetHandle>();
		connection->type = 3;
		connection->parent = session;
		connection->host = to_utf8(call.wide(call[1]));
		connection->port = uint16_t(call.u32(2));
		connection->connect_timeout = session->connect_timeout;
		connection->receive_timeout = session->receive_timeout;
		connection->redirect_policy = session->redirect_policy;
		connection->async = session->async;
		connection->callback = session->callback;
		connection->notifications = session->notifications;
		connection->context = session->context;
		add(call, connection);
	});
	winhttp("WinHttpOpenRequest", 7, [handle_of, fail_handle, add](ApiCall &call) {
		const auto connection = handle_of(call[0], 3);
		if (!connection) { fail_handle(call, call[0]); return; }
		auto request = std::make_shared<InternetHandle>();
		request->type = 13;
		request->parent = connection;
		request->host = connection->host;
		request->verb = call[1] ? to_utf8(call.wide(call[1])) : "GET";
		request->path = call[2] ? to_utf8(call.wide(call[2])) : "/";
		if (!request->path.starts_with('/')) request->path.insert(0, "/");
		request->referrer = call[4] ? to_utf8(call.wide(call[4])) : std::string();
		request->flags = call.u32(6) & flag_secure;
		request->security = request->flags & flag_secure ? security_secure : 0;
		request->port = connection->port ? connection->port : request->flags & flag_secure ? 443 : 80;
		request->connect_timeout = connection->connect_timeout;
		request->receive_timeout = connection->receive_timeout;
		request->redirect_policy = connection->redirect_policy;
		request->decompression = connection->decompression ? connection->decompression : connection->parent->decompression;
		request->async = connection->async;
		request->callback = connection->callback;
		request->notifications = connection->notifications;
		request->context = connection->context;
		std::string accept;
		for (uint64_t at = call[5]; at && accept.size() < 4096; at += call.pointer_width()) {
			const auto entry = call.load_pointer(at);
			if (!entry) break;
			accept += (accept.empty() ? "" : ", ") + to_utf8(call.wide(entry));
		}
		if (!accept.empty()) request->request_headers += "Accept: " + accept + "\r\n";
		add(call, request);
	});
	winhttp("WinHttpAddRequestHeaders", 4, [handle_of, fail_handle, add_headers](ApiCall &call) {
		const auto request = handle_of(call[0], 13);
		if (!request) { fail_handle(call, call[0]); return; }
		if (!call[1]) { call.fail(error_invalid_parameter); return; }
		add_headers(*request, counted(call, call[1], call.u32(2), true), call.u32(3));
		call.ret(1);
	});
	// WINHTTP_OPTION_REDIRECT_POLICY: never, not from HTTPS to HTTP (the default), or always.
	const auto send_now = [perform](InternetHandle &request) -> uint32_t {
		const bool never = request.redirect_policy == 0;
		request.flags = never ? request.flags | flag_no_auto_redirect : request.flags & ~flag_no_auto_redirect;
		request.stays_secure = request.redirect_policy == 1;
		const auto error = perform(request, request.pending_headers, request.upload);
		request.waiting = false;
		request.upload.clear();
		return error;
	};
	winhttp("WinHttpSendRequest", 7, [handle_of, fail_handle, send_now, notify, operate](ApiCall &call) {
		const auto request = handle_of(call[0], 13);
		if (!request) { fail_handle(call, call[0]); return; }
		auto headers = call[1] ? counted(call, call[1], call.u32(2), true) : std::string();
		std::string upload;
		if (call[3] && call.u32(4)) {
			const auto bytes = call.read(call[3], call.u32(4));
			upload.assign(bytes.begin(), bytes.end());
		}
		const uint64_t total = std::max<uint64_t>(call.u32(5), upload.size());
		if (request->async)
			request->context = call[6];
		operate(call, request, 5, [request, send_now, notify, value = call[0], headers, upload, total](ApiCall &inner) -> uint32_t {
			request->pending_headers = headers;
			request->upload = upload;
			request->upload_total = total;
			request->exchange.reset();
			request->waiting = true;
			if (upload.size() >= total)
				if (const auto error = send_now(*request))
					return error;
			notify(inner, *request, value, 0x00400000U, {});
			return 0;
		});
	});
	winhttp("WinHttpWriteData", 4, [handle_of, fail_handle, notify, operate, settled](ApiCall &call) {
		const auto request = handle_of(call[0], 13);
		if (!request) { fail_handle(call, call[0]); return; }
		if (settled(*request) && !request->waiting) { call.fail(12019); return; }
		const auto bytes = call.read(call[1], call.u32(2));
		if (call[3]) call.store<uint32_t>(call[3], call.u32(2));
		operate(call, request, 4, [request, notify, value = call[0], bytes](ApiCall &inner) -> uint32_t {
			if (!request->waiting)
				return 12019;
			request->upload.append(bytes.begin(), bytes.end());
			const uint32_t written = uint32_t(bytes.size());
			notify(inner, *request, value, 0x00100000U, std::span(reinterpret_cast<const uint8_t *>(&written), 4));
			return 0;
		});
	});
	winhttp("WinHttpReceiveResponse", 2, [handle_of, fail_handle, send_now, notify, operate](ApiCall &call) {
		const auto request = handle_of(call[0], 13);
		if (!request) { fail_handle(call, call[0]); return; }
		operate(call, request, 1, [request, send_now, notify, value = call[0]](ApiCall &inner) -> uint32_t {
			if (request->waiting)
				if (const auto error = send_now(*request))
					return error;
			if (!request->exchange)
				return 12019;
			notify(inner, *request, value, 0x00020000U, {});
			return 0;
		});
	});
	winhttp("WinHttpQueryHeaders", 6, [handle_of, fail_handle, answer_header](ApiCall &call) {
		const auto request = handle_of(call[0], 13);
		if (!request) { fail_handle(call, call[0]); return; }
		answer_header(call, request, true, call[2], 3);
	});
	// The count that an asynchronous call names may be gone when its operation ends, so that only the notification tells it.
	winhttp("WinHttpQueryDataAvailable", 2, [handle_of, fail_handle, offload, notify, operate, settled](ApiCall &call) {
		const auto request = handle_of(call[0], 13);
		if (!request) { fail_handle(call, call[0]); return; }
		if (settled(*request) && !request->exchange) { call.fail(12019); return; }
		operate(call, request, 2, [request, offload, notify, value = call[0], count = request->tells() ? 0 : call[1]](ApiCall &inner) -> uint32_t {
			auto *const exchange = request->exchange.get();
			if (!exchange)
				return 12019;
			if (exchange->body.empty() && !exchange->finished)
				if (const auto error = offload([exchange] { return exchange->fill(1); }); error && exchange->body.empty())
					return error;
			if (request->closed)
				return 12017;
			const uint32_t available = uint32_t(std::min<size_t>(exchange->body.size(), UINT32_MAX));
			if (count) inner.store<uint32_t>(count, available);
			notify(inner, *request, value, 0x00040000U, std::span(reinterpret_cast<const uint8_t *>(&available), 4));
			return 0;
		});
	});
	winhttp("WinHttpReadData", 4, [handle_of, fail_handle, offload, deliver, operate, settled, notifying](ApiCall &call) {
		const auto request = handle_of(call[0], 13);
		if (!request) { fail_handle(call, call[0]); return; }
		if (call[3]) call.store<uint32_t>(call[3], 0);
		if (settled(*request) && !request->exchange) { call.fail(12019); return; }
		operate(call, request, 3, [request, offload, deliver, notifying, value = call[0], buffer = call[1], wanted = call.u32(2),
			count = request->tells() ? 0 : call[3]](ApiCall &inner) -> uint32_t {
			auto *const exchange = request->exchange.get();
			if (!exchange)
				return 12019;
			if (exchange->body.size() < wanted && !exchange->finished)
				if (const auto error = offload([exchange, wanted] { return exchange->fill(wanted); }); error && exchange->body.empty())
					return error;
			const size_t taken = std::min<size_t>(wanted, exchange->body.size());
			{
				// Another thread closed the request meanwhile: HANDLE_CLOSING was its last notification and may have freed the buffer.
				std::scoped_lock lock(notifying->lock);
				if (request->closed)
					return 12017;
				if (taken) inner.write(buffer, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(exchange->body.data()), taken));
				if (count) inner.store<uint32_t>(count, uint32_t(taken));
			}
			exchange->body.erase(0, taken);
			// READ_COMPLETE points at the caller's own buffer, with the length read.
			deliver(*request, value, 0x00080000U, buffer, taken);
			return 0;
		});
	});
	winhttp("WinHttpCloseHandle", 1, [&objects, notify, word, notifying](ApiCall &call) {
		const auto handle = objects.object_as<InternetHandle>(call[0]);
		if (!handle) { call.fail(error_invalid_handle); return; }
		{
			std::scoped_lock lock(notifying->lock);
			handle->closed = true;
		}
		handle->cancellation->cancel();
		objects.close(call[0]);
		call.ret(1);
		// WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING carries the handle that is going away.
		notify(call, *handle, call[0], 0x00000800U, word(call[0], call.pointer_width()));
	});
	// WebSockets. An operation on one is over within its call, but in the asynchronous mode a reading or a closing, which wait for the
	// server, go on in a thread of their own. The answer of each call is its error, not a last error.
	constexpr uint32_t error_invalid_operation = 4317, web_socket_type = 14;
	constexpr uint32_t close_complete = 0x02000000, shutdown_complete = 0x04000000; // WINHTTP_CALLBACK_STATUS_*
	enum SocketOperation : uint32_t { socket_send, socket_receive, socket_close, socket_shutdown };
	struct SocketWork {
		uint64_t value;
		std::shared_ptr<InternetHandle> handle;
		SocketOperation operation;
		uint64_t buffer;
		uint32_t room;
		uint16_t status;
		std::string reason;
	};
	const auto socket_of = [handle_of](uint64_t value) {
		const auto handle = handle_of(value, web_socket_type);
		return handle && handle->web_socket ? handle : nullptr;
	};
	// WINHTTP_WEB_SOCKET_ASYNC_RESULT: a WINHTTP_ASYNC_RESULT and the operation that failed.
	const auto socket_done = [notify](ApiCall &call, const SocketWork &work, uint32_t error, uint32_t status, std::span<const uint8_t> information) {
		const size_t width = call.pointer_width();
		if (!error) {
			notify(call, *work.handle, work.value, status, information);
			return;
		}
		std::vector<uint8_t> result(width + 8);
		std::memcpy(result.data() + width, &error, 4);
		std::memcpy(result.data() + width + 4, &work.operation, 4);
		notify(call, *work.handle, work.value, 0x00200000U, result);
	};
	// Reads what has arrived into the program's buffer; the count and the kind are a WINHTTP_WEB_SOCKET_STATUS.
	const auto socket_read = [offload, notifying](ApiCall &call, const SocketWork &work, std::array<uint32_t, 2> &got) -> uint32_t {
		std::string data;
		WebSocket::Kind kind{};
		auto *const socket = work.handle->web_socket.get();
		const auto error = offload([&] { return socket->receive(work.room, data, kind); });
		work.handle->receiving = false;
		if (error)
			return error;
		std::scoped_lock lock(notifying->lock);
		if (work.handle->closed)
			return internet_operation_cancelled;
		if (!data.empty())
			call.write(work.buffer, std::span(reinterpret_cast<const uint8_t *>(data.data()), data.size()));
		got = {uint32_t(data.size()), uint32_t(kind)};
		return 0;
	};
	const auto begin = [run_later, socket_read, socket_done, offload](ApiCall &call, SocketWork work) {
		const bool begun = run_later(call, [work = std::move(work), socket_read, socket_done, offload](ApiCall &inner) {
			if (work.operation == socket_receive) {
				std::array<uint32_t, 2> got{};
				const auto error = socket_read(inner, work, got);
				socket_done(inner, work, error, 0x00080000U, std::span(reinterpret_cast<const uint8_t *>(got.data()), 8));
			} else {
				auto *const socket = work.handle->web_socket.get();
				const auto error = offload([&] { return socket->close(work.status, work.reason); });
				socket_done(inner, work, error, close_complete, {});
			}
		});
		call.ret(begun ? 0 : 8);
	};
	// The request keeps the head of its answer; its connection goes to the new handle.
	winhttp("WinHttpWebSocketCompleteUpgrade", 2, [handle_of, fail_handle, add](ApiCall &call) {
		const auto request = handle_of(call[0], 13);
		if (!request) { fail_handle(call, call[0]); return; }
		if (!request->exchange || request->exchange->descriptor < 0 || request->web_socket_key.empty()) { call.fail(12019); return; }
		auto &answer = *request->exchange;
		std::string proof;
		for (const auto &[name, value] : answer.headers)
			if (lower(name) == "sec-websocket-accept")
				proof = value;
		if (answer.status != 101 || !WebSocket::accepts(request->web_socket_key, proof)) { call.fail(http_invalid_server_response); return; }
		auto made = std::make_shared<InternetHandle>();
		made->type = web_socket_type;
		made->parent = request;
		made->flags = request->flags;
		made->async = request->async;
		made->callback = request->callback;
		made->notifications = request->notifications;
		made->context = call[1];
		made->exchange = std::make_unique<Exchange>();
		made->exchange->descriptor = std::exchange(answer.descriptor, -1);
		made->exchange->tls_context = std::move(answer.tls_context);
		made->exchange->tls = std::move(answer.tls);
		made->web_socket = std::make_unique<WebSocket>(made->exchange->descriptor, made->exchange->tls.get(), made->cancellation->descriptor(),
			std::exchange(answer.input, {}));
		add(call, made);
	});
	winhttp("WinHttpWebSocketSend", 4, [socket_of, offload, socket_done](ApiCall &call) {
		const auto handle = socket_of(call[0]);
		if (!handle || call.u32(1) > 3 || (call.u32(3) && !call[2])) { call.ret(handle ? error_invalid_parameter : error_invalid_handle); return; }
		const auto bytes = call.u32(3) ? call.read(call[2], call.u32(3)) : std::vector<uint8_t>();
		const std::string data(bytes.begin(), bytes.end());
		const auto kind = WebSocket::Kind(call.u32(1));
		const auto error = offload([&] { return handle->web_socket->send(kind, data); });
		call.ret(handle->async && error != error_invalid_operation ? 0 : error);
		const std::array<uint32_t, 2> sent{call.u32(3), call.u32(1)};
		if (error != error_invalid_operation)
			socket_done(call, {call[0], handle, socket_send, 0, 0, 0, {}}, error, 0x00100000U, std::span(reinterpret_cast<const uint8_t *>(sent.data()), 8));
	});
	// WinHttpWebSocketReceive(socket, buffer, length, read, kind): the last two are the answers of the synchronous mode.
	winhttp("WinHttpWebSocketReceive", 5, [socket_of, socket_read, begin](ApiCall &call) {
		const auto handle = socket_of(call[0]);
		if (!handle || !call[1] || !call.u32(2)) { call.ret(handle ? error_invalid_parameter : error_invalid_handle); return; }
		if (std::exchange(handle->receiving, true)) { call.ret(error_invalid_operation); return; }
		SocketWork work{call[0], handle, socket_receive, call[1], call.u32(2), 0, {}};
		if (handle->async) {
			begin(call, std::move(work));
			return;
		}
		std::array<uint32_t, 2> got{};
		const auto error = socket_read(call, work, got);
		if (!error && call[3]) call.store<uint32_t>(call[3], got[0]);
		if (!error && call[4]) call.store<uint32_t>(call[4], got[1]);
		call.ret(error);
	});
	for (const bool closes : {true, false})
		winhttp(closes ? "WinHttpWebSocketClose" : "WinHttpWebSocketShutdown", 4, [socket_of, offload, socket_done, begin, closes](ApiCall &call) {
			constexpr uint32_t longest_reason = 123;
			const auto handle = socket_of(call[0]);
			if (!handle || call.u32(3) > longest_reason || (call.u32(3) && !call[2])) { call.ret(handle ? error_invalid_parameter : error_invalid_handle); return; }
			const auto bytes = call.u32(3) ? call.read(call[2], call.u32(3)) : std::vector<uint8_t>();
			SocketWork work{call[0], handle, closes ? socket_close : socket_shutdown, 0, 0, uint16_t(call.u32(1)), std::string(bytes.begin(), bytes.end())};
			// The answer of the server would go to the reading that is under way.
			if (closes && handle->receiving) { call.ret(error_invalid_operation); return; }
			if (closes && handle->async) {
				begin(call, std::move(work));
				return;
			}
			auto *const socket = handle->web_socket.get();
			const auto error = offload([&] { return closes ? socket->close(work.status, work.reason) : socket->shut_down(work.status, work.reason); });
			call.ret(handle->async && error != error_invalid_operation ? 0 : error);
			if (error != error_invalid_operation)
				socket_done(call, work, error, closes ? close_complete : shutdown_complete, {});
		});
	// WinHttpWebSocketQueryCloseStatus(socket, status, reason, length, consumed), once the server has closed.
	winhttp("WinHttpWebSocketQueryCloseStatus", 5, [socket_of](ApiCall &call) {
		const auto handle = socket_of(call[0]);
		if (!handle || !call[1] || !call[4]) { call.ret(handle ? error_invalid_parameter : error_invalid_handle); return; }
		const auto &socket = *handle->web_socket;
		if (!socket.closed_by_server()) { call.ret(error_invalid_operation); return; }
		const auto &reason = socket.close_reason();
		call.store<uint16_t>(call[1], socket.close_status());
		call.store<uint32_t>(call[4], uint32_t(reason.size()));
		if (call.u32(3) < reason.size() || (!reason.empty() && !call[2])) { call.ret(error_insufficient_buffer); return; }
		if (!reason.empty())
			call.write(call[2], std::span(reinterpret_cast<const uint8_t *>(reason.data()), reason.size()));
		call.ret(0);
	});
	winhttp("WinHttpSetTimeouts", 5, [handle_of](ApiCall &call) {
		const auto handle = handle_of(call[0], 0);
		if (!handle) { call.fail(error_invalid_handle); return; }
		if (call.i32(1) < -1 || call.i32(2) < -1 || call.i32(3) < -1 || call.i32(4) < -1) { call.fail(error_invalid_parameter); return; }
		// 0 and -1 wait without end; a day stands for it.
		const auto span = [](int32_t value) { return std::chrono::milliseconds(value <= 0 ? 86400000 : value); };
		handle->connect_timeout = span(call.i32(2));
		handle->receive_timeout = span(call.i32(4));
		call.ret(1);
	});
	// Options by their WINHTTP_OPTION_* numbers; the ones this client has no use for are accepted.
	winhttp("WinHttpSetOption", 4, [handle_of](ApiCall &call) {
		const auto handle = call[0] ? handle_of(call[0], 0) : nullptr;
		if (call[0] && !handle) { call.fail(error_invalid_handle); return; }
		const uint32_t option = call.u32(1);
		const uint32_t value = call[2] && call.u32(3) >= 4 ? call.load<uint32_t>(call[2]) : 0;
		if (handle) {
			if (option == 3) handle->connect_timeout = std::chrono::milliseconds(value);
			else if (option == 7) handle->receive_timeout = std::chrono::milliseconds(value);
			else if (option == 31) handle->security |= value;
			else if (option == 88) handle->redirect_policy = value;
			// WINHTTP_OPTION_CONTEXT_VALUE: the value the status callback receives.
			else if (option == 45 && call[2] && call.u32(3) >= call.pointer_width()) handle->context = call.load_pointer(call[2]);
			// WINHTTP_OPTION_DECOMPRESSION, which a runtime without zlib does not know.
			else if (option == 118) {
				if (!ContentDecoder::available()) { call.fail(internet_invalid_option); return; }
				handle->decompression = value & 3;
			}
			// WINHTTP_OPTION_PROXY: WINHTTP_PROXY_INFO, with a named proxy or none.
			else if (option == 38) {
				const size_t width = call.pointer_width();
				if (!call[2] || call.u32(3) < width * 3) { call.fail(error_invalid_parameter); return; }
				const auto list = call.load_pointer(call[2] + width), bypass = call.load_pointer(call[2] + width * 2);
				handle->proxy = value == 3 && list ? ProxySettings{to_utf8(call.wide(list)), bypass ? to_utf8(call.wide(bypass)) : std::string()} : ProxySettings{};
			}
			// WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET.
			else if (option == 114) {
				if (handle->type != 13) { call.fail(internet_incorrect_handle_type); return; }
				handle->web_socket_key = WebSocket::make_key();
				handle->request_headers += "Connection: Upgrade\r\nUpgrade: websocket\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: " + handle->web_socket_key + "\r\n";
			}
			// WINHTTP_OPTION_DISABLE_FEATURE with WINHTTP_DISABLE_REDIRECTS.
			else if (option == 63 && (value & 2)) handle->redirect_policy = 0;
		}
		call.ret(1);
	});
	winhttp("WinHttpQueryOption", 4, [handle_of](ApiCall &call) {
		const auto handle = call[0] ? handle_of(call[0], 0) : nullptr;
		const uint32_t option = call.u32(1);
		if (!call[3]) { call.fail(error_invalid_parameter); return; }
		if (call[0] && !handle) { call.fail(error_invalid_handle); return; }
		const uint32_t capacity = call.load<uint32_t>(call[3]);
		std::optional<uint32_t> number;
		// WINHTTP_HANDLE_TYPE_SESSION, _CONNECT and _REQUEST.
		if (handle && option == 9) number = handle->type == 1 ? 1 : handle->type == 3 ? 2 : handle->web_socket ? 4 : 3;
		else if (handle && option == 3) number = uint32_t(handle->connect_timeout.count());
		else if (handle && option == 7) number = uint32_t(handle->receive_timeout.count());
		else if (handle && option == 31) number = handle->security;
		else if (handle && option == 88) number = handle->redirect_policy;
		if (number) {
			if (capacity < 4 || !call[2]) { call.store<uint32_t>(call[3], 4); call.fail(error_insufficient_buffer); return; }
			call.store<uint32_t>(call[2], *number);
			call.store<uint32_t>(call[3], 4);
			call.ret(1);
			return;
		}
		// WINHTTP_OPTION_CONTEXT_VALUE is pointer-sized.
		if (handle && option == 45) {
			const uint32_t width = uint32_t(call.pointer_width());
			if (capacity < width || !call[2]) { call.store<uint32_t>(call[3], width); call.fail(error_insufficient_buffer); return; }
			call.store_pointer(call[2], handle->context);
			call.store<uint32_t>(call[3], width);
			call.ret(1);
			return;
		}
		if (handle && option == 34 && handle->type == 13) {
			const bool secure = handle->flags & flag_secure;
			const auto text = from_utf8((secure ? "https://" : "http://") + handle->host +
				(handle->port != (secure ? 443 : 80) ? ":" + std::to_string(handle->port) : std::string()) + handle->path);
			const size_t bytes = text.size() * 2 + 2;
			if (capacity < bytes || !call[2]) { call.store<uint32_t>(call[3], uint32_t(bytes)); call.fail(error_insufficient_buffer); return; }
			call.put_wide(call[2], text, text.size() + 1);
			call.store<uint32_t>(call[3], uint32_t(bytes - 2));
			call.ret(1);
			return;
		}
		call.fail(internet_invalid_option);
	});
	// The callback serves a handle in the asynchronous mode and the handles made from it afterwards; the answer is the one it had.
	// A synchronous handle accepts one too and never calls it.
	winhttp("WinHttpSetStatusCallback", 4, [handle_of](ApiCall &call) {
		const auto handle = handle_of(call[0], 0);
		if (!handle) {
			call.fail(error_invalid_handle);
			call.ret(call.pointer_width() == 4 ? 0xffffffffULL : UINT64_MAX);
			return;
		}
		const uint64_t previous = handle->callback;
		handle->callback = call[1];
		handle->notifications = call.u32(2);
		call.ret(previous);
	});
	winhttp("WinHttpSetCredentials", 6, [handle_of, fail_handle](ApiCall &call) {
		const auto request = handle_of(call[0], 13);
		if (!request) { fail_handle(call, call[0]); return; }
		request->user = call[3] ? to_utf8(call.wide(call[3])) : std::string();
		request->password = call[4] ? to_utf8(call.wide(call[4])) : std::string();
		call.ret(1);
	});
	// WINHTTP_AUTH_SCHEME_* bits of the challenges the server sent, the first of them, and WINHTTP_AUTH_TARGET_SERVER or _PROXY.
	winhttp("WinHttpQueryAuthSchemes", 4, [handle_of, fail_handle](ApiCall &call) {
		const auto request = handle_of(call[0], 13);
		if (!request) { fail_handle(call, call[0]); return; }
		if (!call[1] || !call[2] || !call[3]) { call.fail(error_invalid_parameter); return; }
		if (!request->exchange) { call.fail(12019); return; }
		static const std::pair<const char *, uint32_t> schemes[] = {{"basic", 1}, {"ntlm", 2}, {"passport1.4", 4}, {"digest", 8}, {"negotiate", 16}};
		const bool proxy = request->exchange->status == 407;
		uint32_t supported = 0, first = 0;
		for (const auto &[name, value] : request->exchange->headers) {
			if (lower(name) != (proxy ? "proxy-authenticate" : "www-authenticate")) continue;
			const auto scheme = lower(value.substr(0, value.find(' ')));
			for (const auto &[known, bit] : schemes)
				if (scheme == known) {
					supported |= bit;
					if (!first) first = bit;
				}
		}
		if (!supported) { call.fail(error_invalid_parameter); return; }
		call.store<uint32_t>(call[1], supported);
		call.store<uint32_t>(call[2], first);
		call.store<uint32_t>(call[3], proxy ? 1 : 0);
		call.ret(1);
	});
	// URL_COMPONENTS: each part is copied when the program gave a buffer, pointed at inside the URL when it gave only a length, and left
	// alone when both are zero. The offsets are those of the structure at the program's pointer width; WinINet's and WinHTTP's differ only
	// in their scheme numbers and in WinINet knowing FTP too. ANSI text is held one byte to a unit, so positions are byte offsets.
	const auto crack_url = [](ApiCall &call, bool wide, bool wininet) {
		if (!call[0] || !call[3]) { call.fail(error_invalid_parameter); return; }
		const uint32_t length = call.u32(1);
		const size_t unit = wide ? 2 : 1;
		std::u16string url;
		if (length) {
			const auto bytes = call.read(call[0], size_t(length) * unit);
			for (size_t at = 0; at < length; ++at)
				url.push_back(wide ? char16_t(bytes[at * 2] | bytes[at * 2 + 1] << 8) : char16_t(bytes[at]));
		} else if (wide) {
			url = call.wide(call[0], 1 << 20);
		} else {
			for (const char byte : call.narrow(call[0], 1 << 20))
				url.push_back(char16_t(uint8_t(byte)));
		}
		const bool wide_pointers = call.pointer_width() == 8;
		struct Part { size_t pointer, length; };
		const Part scheme_part = wide_pointers ? Part{8, 16} : Part{4, 8}, host_part = wide_pointers ? Part{24, 32} : Part{16, 20},
			user_part = wide_pointers ? Part{40, 48} : Part{28, 32}, password_part = wide_pointers ? Part{56, 64} : Part{36, 40},
			path_part = wide_pointers ? Part{72, 80} : Part{44, 48}, extra_part = wide_pointers ? Part{88, 96} : Part{52, 56};
		const size_t scheme_number = wide_pointers ? 20 : 12, port_at = wide_pointers ? 36 : 24;
		const auto scheme_end = url.find(u"://");
		if (scheme_end == url.npos) { call.fail(internet_unrecognized_scheme); return; }
		const auto scheme = lower(to_utf8(url.substr(0, scheme_end)));
		if (scheme != "http" && scheme != "https" && (!wininet || scheme != "ftp")) { call.fail(internet_unrecognized_scheme); return; }
		const size_t authority = scheme_end + 3;
		size_t authority_end = url.find_first_of(u"/?#", authority);
		if (authority_end == url.npos) authority_end = url.size();
		size_t host = authority, user_end = authority, password = authority, password_end = authority;
		bool has_user = false;
		if (const auto at = url.rfind(u'@', authority_end - 1); at != url.npos && at >= authority && authority_end > authority) {
			has_user = true;
			host = at + 1;
			const auto colon = url.find(u':', authority);
			user_end = colon != url.npos && colon < at ? colon : at;
			password = user_end < at ? user_end + 1 : at;
			password_end = at;
		}
		size_t host_end = authority_end;
		uint16_t port = scheme == "https" ? 443 : scheme == "ftp" ? 21 : 80;
		const auto bracket = url.find(u']', host);
		const auto colon = url.rfind(u':', authority_end - 1);
		if (colon != url.npos && colon >= host && (bracket == url.npos || bracket >= authority_end || colon > bracket)) {
			const auto number = std::strtoul(to_utf8(url.substr(colon + 1, authority_end - colon - 1)).c_str(), nullptr, 10);
			if (!number || number > 65535) { call.fail(internet_invalid_url); return; }
			port = uint16_t(number);
			host_end = colon;
		}
		if (host_end == host) { call.fail(internet_invalid_url); return; }
		size_t path_end = url.find_first_of(u"?#", authority_end);
		if (path_end == url.npos) path_end = url.size();
		const uint64_t components = call[3];
		const auto set = [&](Part part, size_t start, size_t end) {
			const uint64_t buffer = call.load_pointer(components + part.pointer);
			const uint32_t room = call.load<uint32_t>(components + part.length);
			if (!buffer && !room) return true;
			const size_t count = end - start;
			if (!buffer) {
				call.store_pointer(components + part.pointer, call[0] + start * unit);
				call.store<uint32_t>(components + part.length, uint32_t(count));
				return true;
			}
			if (room < count + 1) {
				call.store<uint32_t>(components + part.length, uint32_t(count + 1));
				return false;
			}
			if (wide) {
				call.put_wide(buffer, std::u16string_view(url).substr(start, count), count + 1);
			} else {
				std::string text;
				for (const auto character : std::u16string_view(url).substr(start, count))
					text.push_back(char(character));
				call.put_narrow(buffer, text, count + 1);
			}
			call.store<uint32_t>(components + part.length, uint32_t(count));
			return true;
		};
		bool fits = set(scheme_part, 0, scheme_end);
		fits &= set(host_part, host, host_end);
		fits &= set(user_part, authority, has_user ? user_end : authority);
		fits &= set(password_part, password, has_user ? password_end : password);
		// A caller that does not ask for the extra information gets it as part of the path, the way it sends the path on.
		const bool extra_wanted = call.load_pointer(components + extra_part.pointer) || call.load<uint32_t>(components + extra_part.length);
		fits &= set(path_part, authority_end, extra_wanted ? path_end : url.size());
		fits &= set(extra_part, path_end, url.size());
		// INTERNET_SCHEME_FTP, _HTTP and _HTTPS are 1, 3 and 4 in WinINet; WinHTTP numbers HTTP and HTTPS 1 and 2.
		call.store<uint32_t>(components + scheme_number, wininet ? (scheme == "ftp" ? 1 : scheme == "https" ? 4 : 3) : scheme == "https" ? 2 : 1);
		call.store<uint16_t>(components + port_at, port);
		if (!fits) { call.fail(error_insufficient_buffer); return; }
		call.ret(1);
	};
	winhttp("WinHttpCrackUrl", 4, [crack_url](ApiCall &call) { crack_url(call, true, false); });
	registry.add("InternetCrackUrlW", 4, [crack_url](ApiCall &call) { crack_url(call, true, true); });
	registry.add("InternetCrackUrlA", 4, [crack_url](ApiCall &call) { crack_url(call, false, true); });
	// The client keeps no cookies, so there are none for any URL.
	registry.add("InternetGetCookieExW", 6, [](ApiCall &call) { call.fail(259); });
	registry.add("InternetGetCookieExA", 6, [](ApiCall &call) { call.fail(259); });
	registry.add("InternetGetCookieW", 4, [](ApiCall &call) { call.fail(259); });
	registry.add("InternetGetCookieA", 4, [](ApiCall &call) { call.fail(259); });
}

}
