#include "kernel_context.h"
#include "text.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

// The calls of shlwapi.dll on paths and strings that programs use less: paths with variables or in the forms the shell
// shows, spans of characters and sizes as text.

namespace raven {

namespace {

constexpr size_t path_room = 260;

uint64_t serve(const ApiRegistry &registry, ApiCall &call, std::string_view name, std::vector<uint64_t> arguments)
{
	auto inner = call.with(std::move(arguments));
	registry.find(name)->second(inner);
	return inner.result;
}

uint64_t lend_text(ApiCall &call, const std::u16string &text)
{
	std::vector<uint8_t> bytes((text.size() + 1) * 2);
	std::memcpy(bytes.data(), text.data(), text.size() * 2);
	return call.lend(std::move(bytes));
}

void put_path(ApiCall &call, uint64_t address, const std::u16string &path) { call.put_wide(address, path, path.size() + 1); }

// Where the extension of a path starts, or its end.
size_t extension_at(std::u16string_view path)
{
	const auto dot = path.rfind(u'.');
	const auto barrier = path.find_last_of(u"\\ ");
	return dot == path.npos || (barrier != path.npos && barrier > dot) ? path.size() : dot;
}

constexpr uint32_t invalid = 0, long_name = 1, short_name = 2, wildcard = 4, separator = 8;

uint32_t character_kind(char16_t character)
{
	if (character < u' ' || std::u16string_view(u"<>\"|/").find(character) != std::u16string_view::npos)
		return invalid;
	if (character == u'*' || character == u'?')
		return wildcard;
	if (character == u'\\' || character == u':')
		return separator;
	const bool plain = (character >= u'0' && character <= u'9') || (character >= u'a' && character <= u'z') || (character >= u'A' && character <= u'Z') || character > 127;
	return long_name | (plain || std::u16string_view(u"!#$%&'()-.@^_`{}~").find(character) != std::u16string_view::npos ? short_name : 0U);
}
