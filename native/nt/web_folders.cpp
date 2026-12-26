// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.
#include "kernel_context.h"
#include "text.h"

#include <algorithm>
#include <optional>
#include <string>

// The two names of a folder on a web server, netapi32.dll's DavGetHTTPFromUNCPath and DavGetUNCFromHTTPPath:
// \\server@SSL@port\DavWWWRoot\folder and https://server:port/folder.

namespace raven {

namespace {

constexpr uint32_t error_bad_net_path = 53, error_bad_net_name = 67, error_invalid_parameter = 87, error_insufficient_buffer = 122;
constexpr uint32_t plain_port = 80, secure_port = 443;
constexpr std::u16string_view root = u"DavWWWRoot";

struct WebFolder {
	uint32_t error = 0;
	std::u16string server, path;
	bool secure = false;
	uint32_t port = plain_port;
};

std::optional<uint32_t> port_number(std::u16string_view text)
{
	uint32_t port = 0;
	for (const char16_t digit : text) {
		if (digit < u'0' || digit > u'9' || (port = port * 10 + digit - u'0') > 65535)
			return std::nullopt;
	}
	return text.empty() ? std::nullopt : std::optional(port);
}

// What follows the server: its parts are kept as they are, without a separator at the end.
std::u16string folder_path(std::u16string_view text, char16_t separator)
{
	std::u16string path(text);
	std::replace(path.begin(), path.end(), separator == u'/' ? u'\\' : u'/', separator);
	while (path.ends_with(separator))
		path.pop_back();
	return path;
}

WebFolder from_share(std::u16string_view name)
{
	if (!name.starts_with(u"\\\\"))
		return {error_bad_net_name};
	name.remove_prefix(2);
	const auto slash = std::min(name.find(u'\\'), name.size());
	auto server = name.substr(0, slash);
	if (server.empty() || server == u"." || server == u"?")
		return {error_bad_net_name};
	WebFolder folder;
	const auto at = std::min(server.find(u'@'), server.size());
	folder.server = server.substr(0, at);
	server.remove_prefix(at);
	if (server.size() >= 4 && equal_fold(server.substr(0, 4), u"@SSL") && (server.size() == 4 || server[4] == u'@')) {
		folder.secure = true;
		folder.port = secure_port;
		server.remove_prefix(4);
	}
	if (!server.empty()) {
		const auto port = port_number(server.substr(1));
		if (!port)
			return {error_invalid_parameter};
		folder.port = *port;
	}
	name.remove_prefix(slash);
	const auto next = name.empty() ? name.npos : name.find(u'\\', 1);
	if (name.size() > 1 && equal_fold(name.substr(1, next == name.npos ? next : next - 1), root))
		name.remove_prefix(std::min(next, name.size()));
	folder.path = folder_path(name, u'/');
	return folder;
}

WebFolder from_web(std::u16string_view name)
{
	const auto colon = name.find(u':');
	WebFolder folder;
	folder.secure = colon != name.npos && equal_fold(name.substr(0, colon), u"https");
	if (colon == name.npos || (!folder.secure && !equal_fold(name.substr(0, colon), u"http")))
		return {error_invalid_parameter};
	name.remove_prefix(colon + 1);
	if (!name.starts_with(u"//"))
		return {error_bad_net_name};
	name.remove_prefix(2);
	const auto slash = std::min(name.find_first_of(u"/\\"), name.size());
	auto server = name.substr(0, slash);
	folder.port = folder.secure ? secure_port : plain_port;
	if (const auto mark = server.find(u':'); mark != server.npos) {
		const auto port = port_number(server.substr(mark + 1));
		if (!port)
			return {error_bad_net_path};
		folder.port = *port;
		server = server.substr(0, mark);
	}
	if (server.empty())
		return {error_bad_net_path};
	folder.server = server;
	folder.path = folder_path(name.substr(slash), u'\\');
	return folder;
}

std::u16string digits(uint32_t value) { return from_utf8(std::to_string(value)); }

std::u16string web_name(const WebFolder &folder)
{
	auto name = std::u16string(folder.secure ? u"https://" : u"http://") + folder.server;
	if (folder.port != (folder.secure ? secure_port : plain_port))
		name += u":" + digits(folder.port);
	return name + folder.path;
}

std::u16string share_name(const WebFolder &folder)
{
	auto name = u"\\\\" + folder.server + (folder.secure ? u"@SSL" : u"");
	if (folder.port != (folder.secure ? secure_port : plain_port))
		name += u"@" + digits(folder.port);
	return name + u"\\" + std::u16string(root) + folder.path;
}

}

void register_web_folder_api(ApiRegistry &registry)
{
	for (const bool to_web : {true, false})
		// (name, buffer, characters with the terminator)
		registry.add(to_web ? "DavGetHTTPFromUNCPath" : "DavGetUNCFromHTTPPath", 3, [to_web](ApiCall &call) {
			if (!call[0] || !call[1] || !call[2]) {
				call.ret(error_invalid_parameter);
				return;
			}
			const auto name = call.wide(call[0]);
			const auto folder = to_web ? from_share(name) : from_web(name);
			if (folder.error) {
				call.ret(folder.error);
				return;
			}
			const auto text = to_web ? web_name(folder) : share_name(folder);
			const uint32_t capacity = call.load<uint32_t>(call[2]);
			call.store<uint32_t>(call[2], uint32_t(text.size() + 1));
			if (capacity <= text.size()) {
				call.ret(error_insufficient_buffer);
				return;
			}
			call.put_wide(call[1], text, capacity);
			call.ret(0);
		});
}

}
