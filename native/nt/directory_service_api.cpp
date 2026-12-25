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

// DsGetSpn(type, class, service, port, count, instances, ports, names, array): "class/instance[:port][/service]" for each instance, or for the
// computer itself when none is given.
void service_names(ApiCall &call, GuestAllocator &allocator, bool wide)
{
	constexpr uint32_t dns_host = 0, distinguished_host = 1, netbios_host = 2, domain = 3, netbios_domain = 4, service = 5;
	const uint32_t type = call.u32(0);
	const auto service_class = text_at(call, call[1], wide), service_name = text_at(call, call[2], wide);
	const uint32_t count = uint16_t(call[4]);
	if (type > service || service_class.empty() || !call[7] || !call[8] || (count && !call[5]) ||
		(service_name.empty() && (type == domain || type == netbios_domain || type == service))) {
		call.ret(error_invalid_parameter);
		return;
	}
	call.store<uint32_t>(call[7], 0);
	call.store_pointer(call[8], 0);
	if (type == distinguished_host && !count) {
		call.ret(error_no_such_domain);
		return;
	}
	const size_t width = call.pointer_width();
	const uint32_t names = std::max(1U, count);
	RecordBlock block(width);
	for (uint32_t index = 0; index < names; ++index) {
		uint16_t port = uint16_t(call[3]);
		auto instance = count ? text_at(call, call.load_pointer(call[5] + index * width), wide) : host_name(type == netbios_host);
		if (count && call[6])
			if (const auto own = call.load<uint16_t>(call[6] + index * 2))
				port = own;
		auto name = service_class + u"/" + instance;
		if (port)
			name += u":" + from_utf8(std::to_string(port));
		if (type >= domain)
			name += u"/" + service_name;
		put_text(block, name, wide);
	}
	block.end();
	const auto address = block.place(call, allocator);
	call.store_pointer(call[8], address);
	call.store<uint32_t>(call[7], address ? names : 0);
	call.ret(address ? 0 : error_out_of_memory);
}

}

void register_directory_service_api(ApiRegistry &registry, KernelContext &context)
{
	auto &allocator = context.allocator;
	// A controller that is named does not answer; without one there is no domain to find it in. The binding is the last argument.
	for (const auto &[stem, words] : {std::pair{"DsBind", 3}, std::pair{"DsBindWithCred", 4}, std::pair{"DsBindWithSpn", 5}, std::pair{"DsBindWithSpnEx", 6}})
		for (const char *suffix : {"W", "A"})
			registry.add(std::string(stem) + suffix, size_t(words), [words = size_t(words)](ApiCall &call) {
				if (!call[words - 1]) {
					call.ret(error_invalid_parameter);
					return;
				}
				call.store_pointer(call[words - 1], 0);
				call.ret(call[0] ? error_server_unavailable : error_no_such_domain);
			});
	// What works on a binding, of which there is none to give.
	for (const auto &[stem, words] : {std::pair{"DsUnBind", 1}, std::pair{"DsListSites", 2}, std::pair{"DsListServersInSite", 3}, std::pair{"DsListDomainsInSite", 3},
			std::pair{"DsListServersForDomainInSite", 4}, std::pair{"DsListInfoForServer", 3}, std::pair{"DsListRoles", 2}, std::pair{"DsWriteAccountSpn", 5},
			std::pair{"DsGetDomainControllerInfo", 5}, std::pair{"DsMapSchemaGuids", 4}, std::pair{"DsReplicaSync", 4}, std::pair{"DsRemoveDsDomain", 2}})
		for (const char *suffix : {"W", "A"})
			registry.add(std::string(stem) + suffix, size_t(words), [](ApiCall &call) { call.ret(error_invalid_handle); });
	registry.add("DsReplicaGetInfoW", 5, [](ApiCall &call) { call.ret(error_invalid_handle); });
	for (const bool wide : {true, false}) {
		registry.add(wide ? "DsCrackNamesW" : "DsCrackNamesA", 7, [&allocator, wide](ApiCall &call) { crack_names(call, allocator, wide); });
		registry.add(wide ? "DsGetSpnW" : "DsGetSpnA", 9, [&allocator, wide](ApiCall &call) { service_names(call, allocator, wide); });
		registry.add(wide ? "DsFreeNameResultW" : "DsFreeNameResultA", 1, [&allocator](ApiCall &call) {
			if (call[0])
				allocator.release(call[0]);
		});
		registry.add(wide ? "DsFreeSpnArrayW" : "DsFreeSpnArrayA", 2, [&allocator](ApiCall &call) {
			if (call[1])
				allocator.release(call[1]);
		});
	}
}

}
