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
