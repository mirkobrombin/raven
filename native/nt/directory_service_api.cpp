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

// "example.com/Desk/Ann, B": the domain from its DC parts, then the folders from the outermost to the object. The extended form ends the
// folders with a new line, for a caller to split the object's own name off.
std::optional<Canonical> canonical(std::u16string_view text, bool extended)
{
	const auto parts = distinguished(text);
	if (!parts)
		return std::nullopt;
	Canonical result;
	size_t folders = parts->size();
	while (folders && equal_fold((*parts)[folders - 1].key, u"DC"))
		--folders;
	for (size_t index = folders; index < parts->size(); ++index)
		result.domain += (index > folders ? u"." : u"") + (*parts)[index].value;
	if (result.domain.empty())
		return std::nullopt;
	result.name = result.domain;
	if (!folders)
		result.name += extended ? u'\n' : u'/';
	for (size_t index = folders; index-- > 0;) {
		result.name += extended && !index ? u'\n' : u'/';
		for (const auto character : (*parts)[index].value) {
			if (character == u'/')
				result.name += u'\\';
			result.name += character;
		}
	}
	return result;
}

// The form a name is given in: a distinguished one, an account, a canonical one or the like, for a caller that does not say it.
constexpr uint32_t form_unknown = 0, form_distinguished = 1, form_canonical = 7, form_canonical_extended = 9;

void crack_names(ApiCall &call, GuestAllocator &allocator, bool wide)
{
	constexpr uint32_t syntactical_only = 1, name_found = 0, name_no_mapping = 6;
	const uint32_t flags = call.u32(1), offered = call.u32(2), wanted = call.u32(3), count = call.u32(4);
	if (!call[6] || (count && !call[5])) {
		call.ret(error_invalid_parameter);
		return;
	}
	call.store_pointer(call[6], 0);
	if (!(flags & syntactical_only)) {
		call.ret(error_invalid_handle);
		return;
	}
	const size_t width = call.pointer_width();
	RecordBlock block(width);
	block.number(count).next().end();
	for (uint32_t index = 0; index < count; ++index) {
		std::optional<Canonical> name;
		if ((offered == form_distinguished || offered == form_unknown) && (wanted == form_canonical || wanted == form_canonical_extended))
			name = canonical(text_at(call, call.load_pointer(call[5] + index * width), wide), wanted == form_canonical_extended);
		block.number(name ? name_found : name_no_mapping);
		if (name) {
			put_text(block, name->domain, wide);
			put_text(block, name->name, wide);
		} else {
			block.nothing().nothing();
		}
		block.end();
	}
	const auto address = block.place(call, allocator);
	call.store_pointer(call[6], address);
	call.ret(address ? 0 : error_out_of_memory);
}

std::u16string host_name(bool netbios)
{
	char host[256] = {};
	::gethostname(host, sizeof host - 1);
	auto name = from_utf8(host);
	if (netbios) {
		name = name.substr(0, std::min<size_t>(name.find(u'.'), 15));
		for (auto &character : name)
			character = upper_case(character);
	}
	return name;
}
