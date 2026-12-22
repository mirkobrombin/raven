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

void register_forms(ApiRegistry &registry)
{
	registry.add("PathRenameExtensionW", 2, [](ApiCall &call) {
		const auto path = call.wide(call[0]);
		const auto renamed = path.substr(0, extension_at(path)) + call.wide(call[1]);
		if (renamed.size() >= path_room) {
			call.ret(0);
			return;
		}
		put_path(call, call[0], renamed);
		call.ret(1);
	});
	registry.add("PathBuildRootW", 2, [](ApiCall &call) {
		if (call[0] && call.u32(1) < 26)
			put_path(call, call[0], std::u16string(1, char16_t(u'A' + call.u32(1))) + u":\\");
		call.ret(call[0]);
	});
	// The number a browser puts before the extension of a second download goes.
	registry.add("PathUndecorateW", 1, [](ApiCall &call) {
		const auto path = call.wide(call[0]);
		const auto dot = extension_at(path);
		const auto open = path.rfind(u'[', dot);
		if (dot < 3 || path[dot - 1] != u']' || open == path.npos || open + 2 >= dot || !open || path[open - 1] == u'\\')
			return;
		if (path.find_first_not_of(u"0123456789", open + 1) == dot - 1)
			put_path(call, call[0], path.substr(0, open) + path.substr(dot));
	});
	registry.add("PathMakePrettyW", 1, [](ApiCall &call) {
		auto path = call.wide(call[0]);
		if (path.empty() || std::any_of(path.begin(), path.end(), [](char16_t character) { return upper_case(character) != character; })) {
			call.ret(0);
			return;
		}
		std::transform(path.begin() + 1, path.end(), path.begin() + 1, fold_case);
		put_path(call, call[0], path);
		call.ret(1);
	});
	// "file,number": the name stays and the number is the answer.
	registry.add("PathParseIconLocationW", 1, [](ApiCall &call) {
		const auto text = call.wide(call[0]);
		const auto comma = text.rfind(u',');
		int number = 0;
		if (comma != text.npos) {
			const auto digits = to_utf8(text.substr(comma + 1));
			number = std::atoi(digits.c_str());
		}
		auto name = text.substr(0, comma);
		while (!name.empty() && name.back() == u' ')
			name.pop_back();
		if (name.size() > 1 && name.front() == u'"' && name.back() == u'"')
			name = name.substr(1, name.size() - 2);
		put_path(call, call[0], name);
		call.ret(uint32_t(number));
	});
	registry.add("PathGetCharTypeW", 1, [](ApiCall &call) { call.ret(character_kind(char16_t(call.u32(0)))); });
	registry.add("PathGetCharTypeA", 1, [](ApiCall &call) { call.ret(character_kind(char16_t(call.u32(0) & 0xff))); });
	// "\\server" and "\\server\share", with nothing after.
	for (const auto &[name, wanted] : {std::pair<const char *, ptrdiff_t>{"PathIsUNCServerW", 0}, {"PathIsUNCServerShareW", 1}})
		registry.add(name, 1, [wanted](ApiCall &call) {
			const auto path = call[0] ? call.wide(call[0]) : std::u16string();
			call.ret(path.starts_with(u"\\\\") && std::count(path.begin() + 2, path.end(), u'\\') == wanted);
		});
	registry.add("PathIsLFNFileSpecW", 1, [](ApiCall &call) {
		const auto name = call[0] ? call.wide(call[0]) : std::u16string();
		const auto dot = name.find(u'.');
		const size_t stem = std::min(dot, name.size()), rest = dot == name.npos ? 0 : name.size() - dot - 1;
		call.ret(stem > 8 || rest > 3 || name.find(u' ') != name.npos || (dot != name.npos && name.find(u'.', dot + 1) != name.npos));
	});
}
