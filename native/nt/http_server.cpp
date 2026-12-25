#include "http_server.h"

#include "pipe.h"
#include "sandbox.h"
#include "text.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <cstring>
#include <ctime>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <unistd.h>

namespace raven::http {

namespace {

constexpr size_t largest_head = 65536, largest_waiting_body = size_t(1) << 20;

std::string lower(std::string_view text)
{
	std::string result(text);
	std::transform(result.begin(), result.end(), result.begin(), [](unsigned char character) { return char(std::tolower(character)); });
	return result;
}

std::u16string lower(std::u16string_view text)
{
	std::u16string result(text);
	std::transform(result.begin(), result.end(), result.begin(), [](char16_t character) { return character < 128 ? char16_t(std::tolower(character)) : character; });
	return result;
}

std::string_view trimmed(std::string_view text)
{
	while (!text.empty() && (text.front() == ' ' || text.front() == '\t'))
		text.remove_prefix(1);
	while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r'))
		text.remove_suffix(1);
	return text;
}

bool has_token(std::string_view list, std::string_view token)
{
	const auto text = lower(list);
	for (size_t start = 0; start <= text.size();) {
		const auto end = std::min(text.find(',', start), text.size());
		if (trimmed(std::string_view(text).substr(start, end - start)) == token)
			return true;
		start = end + 1;
	}
	return false;
}

template<typename T> bool number(std::string_view text, T &value, int base = 10)
{
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, base);
	return !text.empty() && error == std::errc() && end == text.data() + text.size();
}

// A path without its escapes.
std::u16string unescaped(std::string_view path)
{
	std::string result;
	for (size_t at = 0; at < path.size(); ++at) {
		unsigned value = 0;
		if (path[at] == '%' && at + 2 < path.size() && number(path.substr(at + 1, 2), value, 16) && value) {
			result += char(value);
			at += 2;
		} else {
			result += path[at];
		}
	}
	return from_utf8(result);
}

bool local_name(std::u16string_view host)
{
	return host == u"localhost" || host == u"127.0.0.1" || host == u"[::1]";
}

}

uint32_t verb_number(std::string_view verb)
{
	static constexpr std::string_view verbs[]{"OPTIONS", "GET", "HEAD", "POST", "PUT", "DELETE", "TRACE", "CONNECT", "TRACK", "MOVE", "COPY", "PROPFIND", "PROPPATCH",
		"MKCOL", "LOCK", "UNLOCK", "SEARCH"};
	const auto *const found = std::find(std::begin(verbs), std::end(verbs), verb);
	return found == std::end(verbs) ? 1 : uint32_t(found - verbs) + 3;
}

std::span<const std::string_view> known_headers(bool response)
{
	static constexpr std::string_view of_requests[]{"Cache-Control", "Connection", "Date", "Keep-Alive", "Pragma", "Trailer", "Transfer-Encoding", "Upgrade", "Via",
		"Warning", "Allow", "Content-Length", "Content-Type", "Content-Encoding", "Content-Language", "Content-Location", "Content-MD5", "Content-Range", "Expires",
		"Last-Modified", "Accept", "Accept-Charset", "Accept-Encoding", "Accept-Language", "Authorization", "Cookie", "Expect", "From", "Host", "If-Match",
		"If-Modified-Since", "If-None-Match", "If-Range", "If-Unmodified-Since", "Max-Forwards", "Proxy-Authorization", "Referer", "Range", "TE", "Translate", "User-Agent"};
	static constexpr std::string_view of_responses[]{"Cache-Control", "Connection", "Date", "Keep-Alive", "Pragma", "Trailer", "Transfer-Encoding", "Upgrade", "Via",
		"Warning", "Allow", "Content-Length", "Content-Type", "Content-Encoding", "Content-Language", "Content-Location", "Content-MD5", "Content-Range", "Expires",
		"Last-Modified", "Accept-Ranges", "Age", "ETag", "Location", "Proxy-Authenticate", "Retry-After", "Server", "Set-Cookie", "Vary", "WWW-Authenticate"};
	return response ? std::span<const std::string_view>(of_responses) : std::span<const std::string_view>(of_requests);
}

std::string date_text()
{
	char text[64];
	const auto now = std::time(nullptr);
	std::tm parts{};
	::gmtime_r(&now, &parts);
	static constexpr const char *days[]{"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
	static constexpr const char *months[]{"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
	std::snprintf(text, sizeof text, "%s, %02d %s %d %02d:%02d:%02d GMT", days[parts.tm_wday], parts.tm_mday, months[parts.tm_mon], parts.tm_year + 1900, parts.tm_hour,
		parts.tm_min, parts.tm_sec);
	return text;
}

// ---- addresses ----

std::optional<Prefix> Prefix::parse(std::u16string_view text)
{
	Prefix prefix;
	auto rest = lower(text);
	if (rest.starts_with(u"https://"))
		prefix.secure = true;
	else if (!rest.starts_with(u"http://"))
		return std::nullopt;
	rest.erase(0, prefix.secure ? 8 : 7);
	const auto slash = rest.find(u'/');
	if (slash == rest.npos || rest.back() != u'/')
		return std::nullopt;
	prefix.path = rest.substr(slash);
	auto place = rest.substr(0, slash);
	const auto colon = place.rfind(u':');
	prefix.port = prefix.secure ? 443 : 80;
	if (colon != place.npos && place.find(u']', colon) == place.npos) {
		if (!number(to_utf8(place.substr(colon + 1)), prefix.port) || !prefix.port)
			return std::nullopt;
		place.resize(colon);
	}
	prefix.host = place;
	return place.empty() || prefix.path.find_first_of(u"?#") != rest.npos ? std::nullopt : std::optional(prefix);
}

std::optional<std::pair<int, size_t>> Prefix::fits(std::u16string_view request_host, uint16_t request_port, std::u16string_view request_path) const
{
	const int kind = host == u"+" ? 3 : host == u"*" ? 1 : 2;
	auto asked = lower(request_path);
	if (asked.empty() || asked.back() != u'/')
		asked += u'/';
	if (request_port != port || (kind == 2 && host != request_host) || !asked.starts_with(path))
		return std::nullopt;
	return std::pair(kind, path.size());
}

uint32_t Server::add(Address address)
{
	std::erase_if(addresses, [](const Address &one) { return !one.group && one.queue.expired(); });
	for (const auto &one : addresses)
		if (one.prefix == address.prefix)
			return error_already_exists;
	const auto port = address.prefix.port;
	for (const auto &one : addresses)
		if (one.prefix.port == port && one.prefix.secure != address.prefix.secure)
			return error_already_exists;
	addresses.push_back(std::move(address));
	const auto error = listen(port);
	if (error)
		addresses.pop_back();
	return error;
}

uint32_t Server::remove(const Prefix &prefix, uint64_t group, const Queue *queue)
{
	const auto found = std::find_if(addresses.begin(), addresses.end(), [&](const Address &one) {
		return one.prefix == prefix && one.group == group && (group || one.queue.lock().get() == queue);
	});
	if (found == addresses.end())
		return error_file_not_found;
	addresses.erase(found);
	listen(prefix.port);
	return 0;
}

void Server::remove_group(uint64_t group)
{
	std::vector<uint16_t> ports;
	for (const auto &one : addresses)
		if (one.group == group)
			ports.push_back(one.prefix.port);
	std::erase_if(addresses, [group](const Address &one) { return one.group == group; });
	for (const auto port : ports)
		listen(port);
	groups.erase(group);
}

void Server::close(Listener &listener)
{
	if (listener.open)
		*listener.open = false;
	for (const int descriptor : listener.descriptors)
		::close(descriptor);
	listener.descriptors.clear();
}

// Opens, widens or closes a port, as the addresses on it want: names of this computer alone are heard from it alone, and so is everything
// where the program has no network.
uint32_t Server::listen(uint16_t port)
{
	bool wanted = false, everywhere = false, secure = false;
	for (const auto &one : addresses)
		if (one.prefix.port == port) {
			wanted = true;
			secure = one.prefix.secure;
			everywhere = everywhere || (sandbox().network() && !local_name(one.prefix.host));
		}
	auto &listener = listeners[port];
	if (wanted && !listener.descriptors.empty() && listener.everywhere == everywhere)
		return 0;
	const bool had = !listener.descriptors.empty(), before = listener.everywhere;
	close(listener);
	if (!wanted) {
		listeners.erase(port);
		return 0;
	}
	const auto open = [&](bool wide) {
		listener.everywhere = wide;
		uint32_t error = 0;
		for (const int family : {AF_INET6, AF_INET}) {
			const int descriptor = ::socket(family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0), one = 1;
			sockaddr_in6 six{};
			sockaddr_in four{};
			six.sin6_family = AF_INET6;
			four.sin_family = AF_INET;
			six.sin6_port = four.sin_port = htons(port);
			six.sin6_addr = wide ? in6addr_any : in6addr_loopback;
			four.sin_addr.s_addr = htonl(wide ? INADDR_ANY : INADDR_LOOPBACK);
			if (descriptor < 0) {
				error = family == AF_INET ? error_access_denied : 0;
				continue;
			}
			::setsockopt(descriptor, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
			if (family == AF_INET6)
				::setsockopt(descriptor, IPPROTO_IPV6, IPV6_V6ONLY, &one, sizeof one);
			const auto *const address = family == AF_INET6 ? reinterpret_cast<const sockaddr *>(&six) : reinterpret_cast<const sockaddr *>(&four);
			if (::bind(descriptor, address, family == AF_INET6 ? sizeof six : sizeof four) || ::listen(descriptor, 128)) {
				// A computer without IPv6 has only the other one.
				error = errno == EADDRNOTAVAIL ? error : errno == EADDRINUSE ? error_sharing_violation : error_access_denied;
				::close(descriptor);
				continue;
			}
			listener.descriptors.push_back(descriptor);
		}
		if (error || listener.descriptors.empty()) {
			close(listener);
			return error ? error : error_access_denied;
		}
		listener.open = std::make_shared<bool>(true);
		for (const int descriptor : listener.descriptors)
			context.reactor->add([this, descriptor, secure, open = listener.open] { return !*open || accept(descriptor, secure); }, descriptor, short(POLLIN));
		return uint32_t(0);
	};
	const auto error = open(everywhere);
	if (error && (!had || open(before)))
		listeners.erase(port);
	return error;
}

// ---- connections ----

Connection::~Connection()
{
	if (descriptor >= 0)
		::close(descriptor);
}

std::shared_ptr<Connection> Server::connection(uint64_t id) const
{
	const auto found = connections.find(id);
	return found == connections.end() ? nullptr : found->second;
}

// Takes the connections that wait at a port; the port is watched on.
bool Server::accept(int descriptor, bool secure)
{
	for (;;) {
		const auto connection = std::make_shared<Connection>();
		socklen_t size = sizeof connection->peer;
		connection->descriptor = ::accept4(descriptor, reinterpret_cast<sockaddr *>(&connection->peer), &size, SOCK_NONBLOCK | SOCK_CLOEXEC);
		if (connection->descriptor < 0)
			return false;
		// No certificate is bound to a port, and without one a server ends the connection.
		if (secure)
			continue;
		size = sizeof connection->local;
		::getsockname(connection->descriptor, reinterpret_cast<sockaddr *>(&connection->local), &size);
		const int one = 1;
		::setsockopt(connection->descriptor, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
		connection->id = ++last_id;
		connections.emplace(connection->id, connection);
		watch(connection);
	}
}

// Watches a connection for what it can go on with. One whose program is behind with what it has is not read, so that its peer waits.
void Server::watch(const std::shared_ptr<Connection> &connection)
{
	const bool full = connection->input.size() >= largest_head || (connection->request && connection->request->body.size() >= largest_waiting_body);
	if (!connection->reading && !connection->ended && !connection->broken && !full) {
		connection->reading = true;
		context.reactor->add([this, connection] {
			if (!connection->broken) {
				char byte;
				if (::recv(connection->descriptor, &byte, 1, MSG_PEEK | MSG_DONTWAIT) < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
					return false;
			}
			connection->reading = false;
			read(connection);
			return true;
		}, connection->descriptor, short(POLLIN));
	}
	if (!connection->writing && !connection->broken && !connection->output.empty()) {
		connection->writing = true;
		context.reactor->add([this, connection] {
			pollfd ready{connection->descriptor, POLLOUT, 0};
			if (!connection->broken && ::poll(&ready, 1, 0) <= 0)
				return false;
			connection->writing = false;
			write(connection);
			return true;
		}, connection->descriptor, short(POLLOUT));
	}
}

void Server::read(const std::shared_ptr<Connection> &connection)
{
	uint8_t bytes[16384];
	while (!connection->broken && connection->input.size() < largest_head) {
		const auto size = ::recv(connection->descriptor, bytes, sizeof bytes, MSG_DONTWAIT);
		if (size > 0) {
			connection->input.insert(connection->input.end(), bytes, bytes + size);
			continue;
		}
		if (!size)
			connection->ended = true;
		else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
			return drop(connection);
		break;
	}
	if (!connection->broken)
		advance(connection);
}

void Server::write(const std::shared_ptr<Connection> &connection)
{
	size_t sent = 0;
	while (!connection->broken && sent < connection->output.size()) {
		const auto size = ::send(connection->descriptor, connection->output.data() + sent, connection->output.size() - sent, MSG_DONTWAIT | MSG_NOSIGNAL);
		if (size < 0 && errno == EINTR)
			continue;
		if (size < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
			break;
		if (size < 0)
			return drop(connection);
		sent += size_t(size);
	}
	connection->output.erase(connection->output.begin(), connection->output.begin() + ptrdiff_t(sent));
	if (!connection->output.empty())
		return watch(connection);
	for (const auto &waiting : std::exchange(connection->draining, {}))
		finish(waiting, {0, waiting.size});
	if (connection->closing) {
		::shutdown(connection->descriptor, SHUT_WR);
		drop(connection);
	}
}

void Server::drop(const std::shared_ptr<Connection> &connection)
{
	if (connection->broken)
		return;
	connection->broken = true;
	connection->output.clear();
	::shutdown(connection->descriptor, SHUT_RDWR);
	connections.erase(connection->id);
	for (const auto &waiting : std::exchange(connection->leaving, {}))
		finish(waiting, {});
	for (const auto &waiting : std::exchange(connection->draining, {}))
		finish(waiting, {error_netname_deleted, 0});
	if (const auto request = std::exchange(connection->request, nullptr)) {
		answer_readers(*request);
		for (const auto &one : addresses) {
			const auto group = groups.find(one.group);
			if (const auto queue = one.group && group != groups.end() ? group->second.queue.lock() : one.queue.lock())
				std::erase(queue->arrived, request);
		}
	}
}

void Server::advance(const std::shared_ptr<Connection> &connection)
{
	while (!connection->broken && !connection->closing) {
		if (const auto request = connection->request) {
			take_body(*connection, *request);
			answer_readers(*request);
			// What is left of a body nobody asks for is read only to reach the next request.
			if (!request->finished || (!request->complete && request->keep) || connection->broken)
				break;
			connection->request.reset();
			if (!request->keep) {
				connection->closing = true;
				return write(connection);
			}
		}
		if (!parse(connection))
			break;
	}
	if (connection->broken)
		return;
	if (connection->ended && !connection->request && connection->output.empty())
		return drop(connection);
	watch(connection);
}

void Server::resume(const std::shared_ptr<Connection> &connection)
{
	if (!connection->broken)
		advance(connection);
}

// ---- requests ----

const std::string *Request::header(std::string_view name) const
{
	const auto wanted = lower(name);
	const auto found = std::find_if(headers.begin(), headers.end(), [&](const Header &one) { return lower(one.name) == wanted; });
	return found == headers.end() ? nullptr : &found->value;
}

// Answers for the system itself, and ends the connection.
void Server::refuse(Connection &connection, int status, std::string_view reason, std::string_view text)
{
	const std::string body = "<!DOCTYPE HTML>\r\n<HTML><HEAD><TITLE>" + std::string(reason) + "</TITLE></HEAD>\r\n<BODY><h2>" + std::string(reason) + "</h2>\r\n<hr><p>HTTP Error " +
		std::to_string(status) + ". " + std::string(text) + "</p>\r\n</BODY></HTML>\r\n";
	const std::string answer = "HTTP/1.1 " + std::to_string(status) + " " + std::string(reason) + "\r\nContent-Type: text/html; charset=us-ascii\r\n"
		"Server: Microsoft-HTTPAPI/2.0\r\nDate: " + date_text() + "\r\nConnection: close\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
	connection.output.insert(connection.output.end(), answer.begin(), answer.end());
	connection.closing = true;
	connection.input.clear();
}

// Takes the head of a request; false while it is not all there or when there is nothing to go on with.
bool Server::parse(const std::shared_ptr<Connection> &connection)
{
	auto &input = connection->input;
	const auto refused = [&](std::string_view text) {
		refuse(*connection, 400, "Bad Request", text);
		write(connection);
		return false;
	};
	size_t start = 0;
	while (start + 1 < input.size() && input[start] == '\r' && input[start + 1] == '\n')
		start += 2;
	input.erase(input.begin(), input.begin() + ptrdiff_t(start));
	const std::string_view all(reinterpret_cast<const char *>(input.data()), input.size());
	const auto end = all.find("\r\n\r\n");
	if (end == all.npos)
		return input.size() >= largest_head ? refused("The size of the request headers is too long.") : false;
	const auto request = std::make_shared<Request>();
	std::string_view head = all.substr(0, end + 2);
	const auto line = head.substr(0, head.find("\r\n"));
	head.remove_prefix(line.size() + 2);
	const auto first = line.find(' '), second = line.rfind(' ');
	const auto version = second == line.npos ? std::string_view() : line.substr(second + 1);
	if (first == line.npos || first == second || !first || version.size() != 8 || !version.starts_with("HTTP/") || version[6] != '.' || !std::isdigit(uint8_t(version[5])) ||
		!std::isdigit(uint8_t(version[7])))
		return refused("The request is badly formed.");
	request->verb = line.substr(0, first);
	request->url = line.substr(first + 1, second - first - 1);
	request->major = uint16_t(version[5] - '0');
	request->minor = uint16_t(version[7] - '0');
	while (!head.empty()) {
		const auto text = head.substr(0, head.find("\r\n"));
		head.remove_prefix(text.size() + 2);
		const auto colon = text.find(':');
		if (colon == text.npos || !colon || text[colon - 1] == ' ')
			return refused("The request has an invalid header name.");
		const std::string name(text.substr(0, colon)), value(trimmed(text.substr(colon + 1)));
		const auto folded = lower(name);
		const auto same = std::find_if(request->headers.begin(), request->headers.end(), [&](const Header &one) { return lower(one.name) == folded; });
		// A header given again goes on with the list of the first.
		if (same == request->headers.end())
			request->headers.push_back({name, value});
		else if (folded == "host" || folded == "content-length")
			return refused("The request has an invalid header name.");
		else
			same->value += (folded == "cookie" ? "; " : ", ") + value;
	}
	const auto *const length = request->header("Content-Length"), *const coding = request->header("Transfer-Encoding"), *const host = request->header("Host"),
		*const kept = request->header("Connection"), *const expected = request->header("Expect");
	const bool modern = request->major > 1 || (request->major == 1 && request->minor >= 1);
	if ((coding && (!has_token(*coding, "chunked") || length)) || (length && !number(*length, request->left)) || (modern && !host))
		return refused(modern && !host ? "The request hostname is invalid." : "There is an invalid content length or chunk length in the request.");
	request->chunked = coding != nullptr;
	request->complete = !coding && !request->left;
	request->keep = modern && !(kept && has_token(*kept, "close"));
	request->expects = expected && lower(*expected) == "100-continue";
	std::string_view place = request->url;
	std::string named = host ? *host : "";
	if (const auto scheme = place.find("://"); scheme != place.npos && !place.starts_with('/')) {
		place.remove_prefix(scheme + 3);
		named = place.substr(0, place.find('/'));
		place.remove_prefix(named.size());
	}
	const auto question = std::min(place.find('?'), place.size());
	request->path = unescaped(place.substr(0, question));
	request->query = from_utf8(place.substr(question));
	request->host = lower(from_utf8(named));
	request->connection = connection;
	request->id = ++last_id;
	connection->input.erase(connection->input.begin(), connection->input.begin() + ptrdiff_t(end + 4));
	connection->request = request;
	take_body(*connection, *request);
	route(request);
	return !connection->broken && !connection->closing && !connection->request;
}

// Moves what came of a body to its request, and what is no part of it stays.
void Server::take_body(Connection &connection, Request &request)
{
	auto &input = connection.input;
	size_t used = 0;
	const auto take = [&](size_t size) {
		if (!request.finished)
			request.body.insert(request.body.end(), input.begin() + ptrdiff_t(used), input.begin() + ptrdiff_t(used + size));
		request.received += size;
		used += size;
	};
	if (request.raw) {
		take(input.size());
		request.complete = connection.ended;
	}
	while (!request.complete && used < input.size() && request.body.size() < largest_waiting_body) {
		if (request.left) {
			const auto size = size_t(std::min<uint64_t>(request.left, input.size() - used));
			take(size);
			request.left -= size;
			request.chunk_ended = request.chunked && !request.left;
			request.complete = !request.chunked && !request.left;
			continue;
		}
		const std::string_view rest(reinterpret_cast<const char *>(input.data()) + used, input.size() - used);
		const auto end = rest.find("\r\n");
		if (end == rest.npos)
			break;
		used += end + 2;
		// The end of a chunk, the size of the next, or after the last one trailers up to an empty line.
		if (request.chunk_ended) {
			request.chunk_ended = false;
		} else if (request.trailing) {
			request.complete = !end;
		} else if (!number(trimmed(rest.substr(0, std::min(rest.find(';'), end))), request.left, 16)) {
			request.complete = true;
			request.keep = false;
		} else {
			request.trailing = !request.left;
		}
	}
	input.erase(input.begin(), input.begin() + ptrdiff_t(used));
	if (connection.ended && !request.complete && input.empty()) {
		request.complete = true;
		request.keep = false;
	}
}

void Server::route(const std::shared_ptr<Request> &request)
{
	const auto &connection = request->connection;
	std::u16string host = request->host;
	uint16_t port = 80;
	const auto &local = connection->local;
	port = ntohs(local.ss_family == AF_INET6 ? reinterpret_cast<const sockaddr_in6 &>(local).sin6_port : reinterpret_cast<const sockaddr_in &>(local).sin_port);
	if (const auto colon = host.rfind(u':'); colon != host.npos && host.find(u']', colon) == host.npos)
		host.resize(colon);
	const Address *best = nullptr;
	std::pair<int, size_t> how{};
	for (const auto &one : addresses)
		if (const auto fit = one.prefix.fits(host, port, request->path); fit && (!best || *fit > how)) {
			best = &one;
			how = *fit;
		}
	const auto group = best ? groups.find(best->group) : groups.end();
	const auto queue = !best ? nullptr : group != groups.end() ? group->second.queue.lock() : best->queue.lock();
	if (!queue || queue->stopped || (group != groups.end() && !group->second.active)) {
		connection->request.reset();
		if (!best)
			refuse(*connection, 404, "Not Found", "The requested resource is not found.");
		else
			refuse(*connection, 503, "Service Unavailable", "The service is unavailable.");
		return write(connection);
	}
	request->url_context = best->url_context;
	queue->arrived.push_back(request);
	// The oldest operation that waits for any request takes it.
	const auto waiting = std::find_if(queue->readers.begin(), queue->readers.end(), [](const Waiting &one) { return !one.request; });
	if (waiting == queue->readers.end())
		return;
	const auto one = *waiting;
	queue->readers.erase(waiting);
	if (const auto outcome = receive(*queue, one))
		finish(one, *outcome);
}

std::optional<Outcome> Server::read_body(Request &request, const Waiting &into)
{
	const auto &connection = request.connection;
	if (request.body.empty()) {
		if (request.complete)
			return Outcome{error_handle_eof, 0};
		if (connection->broken)
			return Outcome{error_connection_invalid, 0};
		if (std::exchange(request.expects, false) && !request.received && !request.answered) {
			static constexpr std::string_view go_on = "HTTP/1.1 100 Continue\r\n\r\n";
			connection->output.insert(connection->output.end(), go_on.begin(), go_on.end());
			write(connection);
		}
		return std::nullopt;
	}
	const auto size = std::min<size_t>(request.body.size(), into.size);
	context.process.write_memory(into.buffer, std::span<const uint8_t>(request.body.data(), size));
	request.body.erase(request.body.begin(), request.body.begin() + ptrdiff_t(size));
	return Outcome{0, size};
}

void Server::answer_readers(Request &request)
{
	while (!request.readers.empty()) {
		const auto waiting = request.readers.front();
		const auto outcome = read_body(request, waiting);
		if (!outcome)
			return;
		request.readers.erase(request.readers.begin());
		finish(waiting, *outcome);
	}
}

uint32_t Server::send(Request &request, std::span<const uint8_t> bytes, bool last, bool disconnect)
{
	const auto connection = request.connection;
	if (connection->broken)
		return error_connection_invalid;
	connection->output.insert(connection->output.end(), bytes.begin(), bytes.end());
	if (last) {
		request.finished = true;
		request.keep = request.keep && !disconnect && !request.raw;
		request.body.clear();
		// The rest of a body the program did not ask for is not waited for when the peer was told not to send it.
		if (request.expects || request.raw)
			request.complete = true, request.keep = false;
	}
	write(connection);
	if (last && !connection->broken)
		advance(connection);
	return 0;
}

// ---- operations ----

void Server::finish(const Waiting &waiting, Outcome outcome)
{
	const auto queue = waiting.queue.lock();
	finish_pending_io(context, queue ? queue->port : nullptr, queue ? queue->key : 0, waiting.overlapped, waiting.width, outcome.error, outcome.bytes);
}

void Server::stop(Queue &queue)
{
	queue.stopped = true;
	for (const auto &waiting : std::exchange(queue.readers, {}))
		finish(waiting, {error_operation_aborted, 0});
	for (const auto &request : std::exchange(queue.arrived, {})) {
		request->connection->request.reset();
		refuse(*request->connection, 503, "Service Unavailable", "The service is unavailable.");
		write(request->connection);
	}
	for (const auto &[id, request] : std::exchange(queue.given, {}))
		if (!request->finished)
			drop(request->connection);
	std::erase_if(addresses, [&queue](const Address &one) { return !one.group && one.queue.lock().get() == &queue; });
}

void Queue::last_handle_closed()
{
	if (!stopped)
		server.stop(*this);
}

// Ends the operations of the queue that wait, or the one of an OVERLAPPED.
bool Queue::cancel(uint64_t overlapped)
{
	std::vector<Waiting> found;
	const auto take = [&](std::vector<Waiting> &list) {
		for (auto one = list.begin(); one != list.end();) {
			if (one->queue.lock().get() == this && (!overlapped || one->overlapped == overlapped)) {
				found.push_back(*one);
				one = list.erase(one);
			} else {
				++one;
			}
		}
	};
	take(readers);
	for (const auto &[id, request] : given) {
		take(request->readers);
		take(request->connection->leaving);
		take(request->connection->draining);
	}
	for (const auto &waiting : found)
		server.finish(waiting, {error_operation_aborted, 0});
	return !found.empty();
}

}
