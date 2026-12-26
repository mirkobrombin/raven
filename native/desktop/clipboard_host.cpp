#include "clipboard_host.h"

#include "graphics/png_codec.h"
#include "nt/host_names.h"
#include "nt/shared_names.h"
#include "nt/text.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <exception>
#include <optional>
#include <span>

namespace raven {

namespace {

constexpr uint32_t format_text = 1, format_bitmap = 2, format_dib = 8, format_unicode_text = 13, format_files = 15, format_dib5 = 17;
constexpr std::string_view text_forms[] = {"text/plain;charset=utf-8", "text/plain;charset=UTF-8", "UTF8_STRING", "text/plain"};
constexpr std::string_view rich_forms[] = {"text/rtf", "application/rtf", "text/richtext"};
constexpr size_t info_header = 40, info5_header = 124, file_header = 14, files_header = 20;

template <typename Range> bool among(const Range &range, std::string_view text)
{
	return std::find(std::begin(range), std::end(range), text) != std::end(range);
}

uint32_t named_format(const std::u16string &name)
{
	return registered_names().add(u"clipboard:" + name, true);
}

uint32_t html_format()
{
	static const uint32_t number = named_format(u"HTML Format");
	return number;
}

uint32_t rich_format()
{
	static const uint32_t number = named_format(u"Rich Text Format");
	return number;
}

std::vector<uint8_t> as_bytes(std::string_view text)
{
	return {text.begin(), text.end()};
}

std::vector<uint8_t> wide_bytes(const std::u16string &text)
{
	const auto *from = reinterpret_cast<const uint8_t *>(text.data());
	return {from, from + text.size() * 2};
}

uint32_t word_at(std::span<const uint8_t> bytes, size_t at, size_t width = 4)
{
	uint32_t value = 0;
	if (at + width <= bytes.size())
		std::memcpy(&value, bytes.data() + at, width);
	return value;
}

void put_word(std::vector<uint8_t> &bytes, uint32_t value, size_t width = 4)
{
	for (size_t at = 0; at < width; ++at)
		bytes.push_back(uint8_t(value >> (8 * at)));
}

// Windows ends lines with two characters, the host with one.
std::u16string windows_lines(const std::u16string &text)
{
	std::u16string out;
	for (const auto character : text) {
		if (character == u'\n' && (out.empty() || out.back() != u'\r'))
			out.push_back(u'\r');
		out.push_back(character);
	}
	return out;
}

std::string host_lines(const std::string &text)
{
	std::string out;
	for (size_t at = 0; at < text.size(); ++at)
		if (text[at] != '\r' || at + 1 >= text.size() || text[at + 1] != '\n')
			out.push_back(text[at]);
	return out;
}
