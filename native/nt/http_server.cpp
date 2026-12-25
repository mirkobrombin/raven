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
