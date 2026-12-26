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

// HTML on the Windows clipboard begins with the places, in bytes, of the page and of the fragment that was copied.
std::string windows_html(const std::string &page)
{
	static constexpr std::string_view opening = "<!--StartFragment-->", closing = "<!--EndFragment-->";
	std::string body = page;
	if (body.find(opening) == std::string::npos || body.find(closing) == std::string::npos) {
		if (body.find("<html") != std::string::npos || body.find("<HTML") != std::string::npos)
			body = std::string(opening) + body + std::string(closing);
		else
			body = "<html><body>\r\n" + std::string(opening) + body + std::string(closing) + "\r\n</body></html>";
	}
	const auto header = [](size_t start, size_t end, size_t first, size_t last) {
		std::array<char, 128> text{};
		const int length = std::snprintf(text.data(), text.size(), "Version:0.9\r\nStartHTML:%010zu\r\nEndHTML:%010zu\r\nStartFragment:%010zu\r\nEndFragment:%010zu\r\n",
			start, end, first, last);
		return std::string(text.data(), size_t(std::max(length, 0)));
	};
	const size_t length = header(0, 0, 0, 0).size();
	return header(length, length + body.size(), length + body.find(opening) + opening.size(), length + body.find(closing)) + body;
}

std::string host_html(const std::string &text)
{
	const auto place = [&](std::string_view name) -> std::optional<size_t> {
		const auto at = text.find(name);
		if (at == std::string::npos || at > 512)
			return std::nullopt;
		size_t value = 0, digits = 0;
		for (size_t index = at + name.size(); index < text.size() && std::isdigit(static_cast<unsigned char>(text[index])) && digits < 12; ++index, ++digits)
			value = value * 10 + size_t(text[index] - '0');
		return digits ? std::optional(value) : std::nullopt;
	};
	auto start = place("StartHTML:"), end = place("EndHTML:");
	// Without a page around it, as with -1 for its start, the fragment is all there is.
	if (!start || !end || *end <= *start || *end > text.size()) {
		start = place("StartFragment:");
		end = place("EndFragment:");
	}
	if (!start || !end || *end <= *start || *end > text.size())
		return {};
	return text.substr(*start, *end - *start);
}

std::string escaped(const std::string &path)
{
	std::string out = "file://";
	for (const char character : path) {
		const auto byte = static_cast<unsigned char>(character);
		if (std::isalnum(byte) || std::strchr("/-_.~!$&'()*+,;=:@", character)) {
			out.push_back(character);
			continue;
		}
		std::array<char, 4> code{};
		(void)std::snprintf(code.data(), code.size(), "%%%02X", byte);
		out += code.data();
	}
	return out;
}

std::string plain_path(std::string_view address)
{
	if (!address.starts_with("file://"))
		return {};
	address.remove_prefix(7);
	// The machine's name may stand before the path.
	const auto slash = address.find('/');
	if (slash == std::string_view::npos)
		return {};
	address.remove_prefix(slash);
	std::string out;
	const auto digit = [](char character) { return character <= '9' ? character - '0' : (character | 32) - 'a' + 10; };
	for (size_t at = 0; at < address.size(); ++at) {
		if (address[at] == '%' && at + 2 < address.size() && std::isxdigit(static_cast<unsigned char>(address[at + 1])) &&
			std::isxdigit(static_cast<unsigned char>(address[at + 2]))) {
			out.push_back(char(digit(address[at + 1]) * 16 + digit(address[at + 2])));
			at += 2;
		} else
			out.push_back(address[at]);
	}
	return out;
}

// A DROPFILES structure: where the names begin, a point that means nothing here, and that they are wide; then the names, each with its
// zero, and one more.
std::vector<uint8_t> windows_files(const std::string &list, const ClipboardPaths &paths)
{
	std::u16string names;
	for (size_t at = 0; at < list.size();) {
		const auto end = std::min(list.find_first_of("\r\n", at), list.size());
		const auto line = std::string_view(list).substr(at, end - at);
		at = end + 1;
		if (line.empty() || line.front() == '#')
			continue;
		const auto host = plain_path(line);
		const auto name = host.empty() || !paths.guest ? std::u16string() : paths.guest(host);
		if (!name.empty())
			names += name + u'\0';
	}
	if (names.empty())
		return {};
	names.push_back(u'\0');
	std::vector<uint8_t> bytes;
	put_word(bytes, files_header);
	for (int index = 0; index < 3; ++index)
		put_word(bytes, 0);
	put_word(bytes, 1);
	const auto text = wide_bytes(names);
	bytes.insert(bytes.end(), text.begin(), text.end());
	return bytes;
}

std::string host_files(const std::vector<uint8_t> &bytes, const ClipboardPaths &paths)
{
	const size_t start = word_at(bytes, 0);
	const bool wide = word_at(bytes, 16) != 0;
	std::string list;
	if (start < files_header || !paths.host)
		return list;
	for (size_t at = start; at < bytes.size();) {
		std::u16string name;
		if (wide) {
			for (; at + 2 <= bytes.size() && word_at(bytes, at, 2); at += 2)
				name.push_back(char16_t(word_at(bytes, at, 2)));
			at += 2;
		} else {
			std::string narrow;
			for (; at < bytes.size() && bytes[at]; ++at)
				narrow.push_back(char(bytes[at]));
			++at;
			name = from_ansi(narrow, system_ansi_page());
		}
		if (name.empty())
			break;
		if (const auto host = paths.host(name); !host.empty())
			list += escaped(host.string()) + "\r\n";
	}
	return list;
}

// Where the pixels of a packed picture begin: after its header, the masks that follow a short one and its colours.
size_t pixels_offset(std::span<const uint8_t> dib)
{
	const size_t header = word_at(dib, 0);
	const uint32_t depth = word_at(dib, 14, 2), compression = word_at(dib, 16);
	size_t colours = word_at(dib, 32);
	if (depth <= 8 && !colours)
		colours = size_t(1) << depth;
	return header + (header == info_header && compression == 3 ? 12 : 0) + colours * 4;
}

std::vector<uint8_t> without_file_header(const std::string &file)
{
	if (file.size() < file_header + info_header || !file.starts_with("BM"))
		return {};
	const auto bytes = as_bytes(file);
	const std::span<const uint8_t> dib(bytes.data() + file_header, bytes.size() - file_header);
	const size_t place = word_at(bytes, 10), packed = pixels_offset(dib);
	if (word_at(dib, 0) < info_header || place < file_header + packed || place > bytes.size())
		return {};
	// On the clipboard the pixels follow the header at once; a file may leave room between them.
	std::vector<uint8_t> out(dib.begin(), dib.begin() + ptrdiff_t(packed));
	out.insert(out.end(), bytes.begin() + ptrdiff_t(place), bytes.end());
	return out;
}

std::string with_file_header(const std::vector<uint8_t> &dib)
{
	if (dib.size() < info_header || word_at(dib, 0) < info_header || pixels_offset(dib) > dib.size())
		return {};
	std::vector<uint8_t> file{'B', 'M'};
	put_word(file, uint32_t(file_header + dib.size()));
	put_word(file, 0);
	put_word(file, uint32_t(file_header + pixels_offset(dib)));
	file.insert(file.end(), dib.begin(), dib.end());
	return {file.begin(), file.end()};
}
