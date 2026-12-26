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
