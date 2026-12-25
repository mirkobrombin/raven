#include "kernel_context.h"
#include "record_block.h"
#include "text.h"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <unistd.h>

// ntdsapi.dll: the directory of a domain. The computer belongs to none, so no call reaches one; what is only text, the names of services and
// distinguished names, is worked out here.

namespace raven {

namespace {

constexpr uint32_t error_invalid_handle = 6, error_out_of_memory = 8, error_invalid_parameter = 87, error_no_such_domain = 1355,
	error_server_unavailable = 1722;

std::string narrow_text(std::u16string_view text) { return to_ansi(text, system_ansi_page()); }

std::u16string text_at(ApiCall &call, uint64_t address, bool wide)
{
	if (!address)
		return {};
	return wide ? call.wide(address) : from_ansi(call.narrow(address), system_ansi_page());
}

void put_text(RecordBlock &block, std::u16string_view text, bool wide)
{
	if (wide) {
		block.text(text);
		return;
	}
	const auto bytes = narrow_text(text);
	std::vector<uint8_t> data(bytes.begin(), bytes.end());
	data.push_back(0);
	block.bytes(std::move(data));
}

struct NamePart {
	std::u16string key, value;
};

// The parts of a distinguished name, "CN=Ann\, B,OU=Desk,DC=example,DC=com"; none when the text is not one.
std::optional<std::vector<NamePart>> distinguished(std::u16string_view text)
{
	std::vector<NamePart> parts;
	size_t at = 0;
	while (at < text.size()) {
		while (at < text.size() && text[at] == u' ')
			++at;
		const auto equals = text.find(u'=', at);
		if (equals == text.npos || equals == at)
			return std::nullopt;
		NamePart part{std::u16string(text.substr(at, equals - at)), {}};
		for (at = equals + 1; at < text.size() && text[at] != u','; ++at) {
			if (text[at] == u'\\' && at + 1 < text.size())
				++at;
			part.value += text[at];
		}
		if (part.value.empty())
			return std::nullopt;
		parts.push_back(std::move(part));
		if (at < text.size())
			++at;
	}
	return parts.empty() ? std::nullopt : std::optional(std::move(parts));
}

struct Canonical {
	std::u16string domain, name;
};
