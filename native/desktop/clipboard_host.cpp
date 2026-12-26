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

std::vector<uint8_t> dib_of(const Pixels &pixels)
{
	std::vector<uint8_t> dib;
	const uint32_t size = pixels.width * pixels.height * 4;
	put_word(dib, info5_header);
	put_word(dib, pixels.width);
	put_word(dib, pixels.height);
	put_word(dib, 1, 2);
	put_word(dib, 32, 2);
	put_word(dib, 3);
	put_word(dib, size);
	for (int index = 0; index < 4; ++index)
		put_word(dib, 0);
	for (const uint32_t mask : {0xff0000U, 0xff00U, 0xffU, 0xff000000U})
		put_word(dib, mask);
	put_word(dib, 0x73524742);
	dib.resize(info5_header);
	// LCS_GM_IMAGES as the intent, after the end points and the gammas that an sRGB picture leaves empty.
	dib[108] = 4;
	dib.reserve(info5_header + size);
	for (uint32_t row = pixels.height; row--;)
		for (uint32_t column = 0; column < pixels.width; ++column) {
			const auto *from = &pixels.rgba[(size_t(row) * pixels.width + column) * 4];
			dib.insert(dib.end(), {from[2], from[1], from[0], from[3]});
		}
	return dib;
}

uint8_t masked(uint32_t value, uint32_t mask)
{
	if (!mask)
		return 0;
	const int shift = __builtin_ctz(mask);
	const uint32_t most = mask >> shift;
	return uint8_t(((value & mask) >> shift) * uint64_t(255) / most);
}

std::optional<Pixels> pixels_of(const std::vector<uint8_t> &dib)
{
	const size_t header = word_at(dib, 0);
	const int32_t width = int32_t(word_at(dib, 4)), height = int32_t(word_at(dib, 8));
	const uint32_t depth = word_at(dib, 14, 2), compression = word_at(dib, 16);
	const uint32_t rows = uint32_t(height < 0 ? -int64_t(height) : height);
	if (header < info_header || width <= 0 || width > 16384 || !rows || rows > 16384 || (compression != 0 && compression != 3))
		return std::nullopt;
	if (depth != 1 && depth != 4 && depth != 8 && depth != 16 && depth != 24 && depth != 32)
		return std::nullopt;
	const size_t start = pixels_offset(dib), stride = (size_t(width) * depth + 31) / 32 * 4;
	if (start + stride * rows > dib.size())
		return std::nullopt;
	std::array<uint32_t, 4> masks{0xff0000, 0xff00, 0xff, 0};
	if (depth == 16)
		masks = {0x7c00, 0x3e0, 0x1f, 0};
	if (compression == 3)
		for (size_t index = 0; index < (header >= 56 ? 4 : 3); ++index)
			masks[index] = word_at(dib, 40 + index * 4);
	Pixels pixels{uint32_t(width), rows, std::vector<uint8_t>(size_t(width) * rows * 4)};
	bool transparent = false;
	for (uint32_t row = 0; row < rows; ++row) {
		const auto line = std::span(dib).subspan(start + stride * (height < 0 ? row : rows - 1 - row), stride);
		for (uint32_t column = 0; column < uint32_t(width); ++column) {
			auto *out = &pixels.rgba[(size_t(row) * uint32_t(width) + column) * 4];
			out[3] = 255;
			if (depth <= 8) {
				const uint32_t index = line[column * depth / 8] >> (8 - depth - column * depth % 8) & ((1U << depth) - 1);
				const uint32_t colour = word_at(dib, start - size_t(word_at(dib, 32) ? word_at(dib, 32) : 1U << depth) * 4 + index * 4);
				out[0] = uint8_t(colour >> 16);
				out[1] = uint8_t(colour >> 8);
				out[2] = uint8_t(colour);
				continue;
			}
			const uint32_t value = word_at(line, size_t(column) * depth / 8, depth / 8);
			for (size_t part = 0; part < 3; ++part)
				out[part] = masked(value, masks[part]);
			if (masks[3])
				out[3] = masked(value, masks[3]);
			transparent |= out[3] != 0;
		}
	}
	// A picture that is clear all over only has nothing in its fourth byte.
	if (depth > 8 && !transparent)
		for (size_t at = 3; at < pixels.rgba.size(); at += 4)
			pixels.rgba[at] = 255;
	return pixels;
}

}

const std::string &raven_form()
{
	static const std::string form = "application/x-raven-clipboard-" + prefix_tag();
	return form;
}

std::vector<std::string> host_forms(const ClipboardState &state)
{
	std::vector<std::string> forms;
	const auto has = [&](uint32_t format) {
		return std::any_of(state.formats.begin(), state.formats.end(), [&](const auto &entry) { return entry.format == format; });
	};
	if (has(format_unicode_text))
		forms.insert(forms.end(), std::begin(text_forms), std::end(text_forms));
	if (has(html_format()))
		forms.emplace_back("text/html");
	if (has(rich_format()))
		forms.insert(forms.end(), std::begin(rich_forms), std::end(rich_forms));
	if (has(format_files))
		forms.emplace_back("text/uri-list");
	if (has(format_dib))
		forms.insert(forms.end(), {"image/png", "image/bmp"});
	if (!forms.empty())
		forms.push_back(raven_form());
	return forms;
}

std::vector<std::string> wanted_forms(const std::set<std::string> &offered)
{
	std::vector<std::string> wanted;
	const auto first_of = [&](const auto &forms) {
		for (const std::string_view form : forms)
			if (offered.contains(std::string(form))) {
				wanted.emplace_back(form);
				return;
			}
	};
	first_of(text_forms);
	first_of(std::array<std::string_view, 1>{"text/html"});
	first_of(rich_forms);
	first_of(std::array<std::string_view, 1>{"text/uri-list"});
	first_of(std::array<std::string_view, 2>{"image/png", "image/bmp"});
	return wanted;
}

HostClipboard from_host_forms(const std::map<std::string, std::string> &forms, const ClipboardPaths &paths)
{
	HostClipboard taken;
	const auto add = [&](uint32_t format, std::vector<uint8_t> bytes) {
		if (format && !bytes.empty())
			taken.formats.emplace_back(format, std::move(bytes));
	};
	taken.sum = 14695981039346656037ULL;
	const auto mix = [&](std::string_view text) {
		for (const char character : text)
			taken.sum = (taken.sum ^ static_cast<unsigned char>(character)) * 1099511628211ULL;
		taken.sum = (taken.sum ^ 0x100) * 1099511628211ULL;
	};
	for (const auto &[form, data] : forms) {
		mix(form);
		mix(data);
		if (data.empty())
			continue;
		if (among(text_forms, form))
			add(format_unicode_text, wide_bytes(windows_lines(from_utf8(data)) + u'\0'));
		else if (form == "text/html")
			add(html_format(), as_bytes(windows_html(data) + '\0'));
		else if (among(rich_forms, form))
			add(rich_format(), as_bytes(data + '\0'));
		else if (form == "text/uri-list")
			add(format_files, windows_files(data, paths));
		else if (form == "image/bmp")
			add(format_dib, without_file_header(data));
		else if (form == "image/png") {
			try {
				add(format_dib5, dib_of(decode_png(as_bytes(data))));
			} catch (const std::exception &) {
				// A damaged picture is none.
			}
		}
	}
	return taken;
}

std::vector<uint32_t> formats_of_host_form(std::string_view form)
{
	if (among(text_forms, form))
		return {format_unicode_text, format_text};
	if (form == "text/html")
		return {html_format()};
	if (among(rich_forms, form))
		return {rich_format()};
	if (form == "text/uri-list")
		return {format_files};
	if (form == "image/png" || form == "image/bmp")
		return {format_dib5, format_dib, format_bitmap};
	return {};
}

std::string to_host_form(std::string_view form, uint32_t format, const std::vector<uint8_t> &bytes, const ClipboardPaths &paths)
{
	// Text ends at its first zero, whatever lies after it in its memory.
	const auto narrow = std::string(bytes.begin(), std::find(bytes.begin(), bytes.end(), 0));
	if (among(text_forms, form)) {
		if (format == format_text)
			return host_lines(to_utf8(from_ansi(narrow, system_ansi_page())));
		std::u16string text;
		for (size_t at = 0; at + 2 <= bytes.size() && word_at(bytes, at, 2); at += 2)
			text.push_back(char16_t(word_at(bytes, at, 2)));
		return host_lines(to_utf8(text));
	}
	if (form == "text/html")
		return host_html(narrow);
	if (among(rich_forms, form))
		return narrow;
	if (form == "text/uri-list")
		return host_files(bytes, paths);
	if (form == "image/bmp")
		return with_file_header(bytes);
	if (form == "image/png")
		if (const auto pixels = pixels_of(bytes))
			return encode_png(*pixels);
	return {};
}

}
