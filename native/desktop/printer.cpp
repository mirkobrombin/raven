#include "printer.h"
#include "nt/text.h"

#include <algorithm>
#include <cstring>

namespace raven {

namespace {

constexpr Paper papers[] = {{1, "Letter", 2159, 2794}, {5, "Legal", 2159, 3556}, {7, "Executive", 1842, 2667}, {8, "A3", 2970, 4200},
	{9, "A4", 2100, 2970}, {11, "A5", 1480, 2100}, {12, "B4 (JIS)", 2570, 3640}, {13, "B5 (JIS)", 1820, 2570}, {20, "Envelope #10", 1048, 2413},
	{27, "Envelope DL", 1100, 2200}, {28, "Envelope C5", 1620, 2290}, {70, "A6", 1050, 1480}};

// dmFields.
constexpr uint32_t has_orientation = 0x1, has_paper = 0x2, has_length = 0x4, has_width = 0x8, has_copies = 0x100, has_quality = 0x400, has_color = 0x800,
	has_duplex = 0x1000, has_resolution = 0x2000, has_collate = 0x8000, has_form = 0x10000;

// The printer's name is shorter in the narrow form, and what follows it lies as much earlier.
constexpr size_t name_characters = 32, fields_at = 72, orientation_at = 76, paper_at = 78, length_at = 80, width_at = 82, scale_at = 84, copies_at = 86,
	source_at = 88, quality_at = 90, color_at = 92, duplex_at = 94, resolution_at = 96, collate_at = 100, form_at = 102;

const Paper *paper_of(int16_t number)
{
	const auto found = std::find_if(std::begin(papers), std::end(papers), [number](const Paper &paper) { return paper.number == number; });
	return found == std::end(papers) ? nullptr : found;
}

void append(std::vector<uint8_t> &bytes, const std::string &text) { bytes.insert(bytes.end(), text.begin(), text.end()); }

}

std::span<const Paper> printer_papers() { return papers; }

bool PrinterSettings::merge(std::span<const uint8_t> mode, bool wide)
{
	const size_t shift = wide ? 0 : name_characters;
	if (mode.size() < collate_at + 2 - shift)
		return false;
	const auto word = [&](size_t at) {
		int16_t value;
		std::memcpy(&value, mode.data() + at - shift, 2);
		return value;
	};
	uint32_t fields;
	std::memcpy(&fields, mode.data() + fields_at - shift, 4);
	if ((fields & has_orientation) && (word(orientation_at) == 1 || word(orientation_at) == 2))
		orientation = word(orientation_at);
	// A number the printer does not know leaves the paper as it was; a width and a length of its own go before the number.
	if ((fields & has_paper) && (paper_of(word(paper_at)) || word(paper_at) == 256)) {
		paper = word(paper_at);
		length = width = 0;
	}
	if ((fields & has_length) && word(length_at) > 0)
		length = word(length_at);
	if ((fields & has_width) && word(width_at) > 0)
		width = word(width_at);
	if ((fields & has_copies) && word(copies_at) > 0)
		copies = std::min<int16_t>(word(copies_at), 999);
	if ((fields & has_color) && (word(color_at) == 1 || word(color_at) == 2))
		color = word(color_at);
	if ((fields & has_duplex) && word(duplex_at) >= 1 && word(duplex_at) <= 3)
		duplex = word(duplex_at);
	if (fields & has_collate)
		collate = word(collate_at) != 0;
	return true;
}

std::vector<uint8_t> PrinterSettings::mode(const std::string &printer, bool wide) const
{
	std::vector<uint8_t> bytes(wide ? wide_size : narrow_size, 0);
	const size_t shift = wide ? 0 : name_characters;
	const auto put = [&bytes](size_t at, uint32_t value, size_t size) { std::memcpy(bytes.data() + at, &value, size); };
	const auto text = [&](size_t at, const std::string &value) {
		if (wide) {
			const auto name = from_utf8(value).substr(0, name_characters - 1);
			std::memcpy(bytes.data() + at, name.data(), name.size() * 2);
		} else {
			const auto name = to_ansi(from_utf8(value), 1252).substr(0, name_characters - 1);
			std::memcpy(bytes.data() + at, name.data(), name.size());
		}
	};
	text(0, printer);
	put(64 - shift, 0x0401, 2);
	put(66 - shift, 1, 2);
	put(68 - shift, uint32_t(bytes.size()), 2);
	const auto *sheet = paper_of(paper);
	put(fields_at - shift, has_orientation | has_paper | has_copies | has_quality | has_color | has_duplex | has_resolution | has_collate |
		(length ? has_length : 0) | (width ? has_width : 0) | (sheet ? has_form : 0), 4);
	const std::pair<size_t, int16_t> words[] = {{orientation_at, orientation}, {paper_at, paper}, {length_at, length}, {width_at, width}, {scale_at, 100},
		{copies_at, copies}, {source_at, 7}, {quality_at, int16_t(resolution())}, {color_at, color}, {duplex_at, duplex}, {resolution_at, int16_t(resolution())},
		{collate_at, collate}};
	for (const auto &[at, value] : words)
		put(at - shift, uint16_t(value), 2);
	if (sheet)
		text(form_at - shift, sheet->name);
	return bytes;
}

std::array<int32_t, 2> PrinterSettings::size() const
{
	const auto *sheet = paper_of(paper);
	const auto &usual = sheet ? *sheet : *paper_of(9);
	const int32_t across = width ? width : usual.width, down = length ? length : usual.height;
	return orientation == 2 ? std::array{down, across} : std::array{across, down};
}

std::array<int32_t, 2> PrinterSettings::pixels() const
{
	const auto [across, down] = size();
	const int64_t density = resolution();
	return {std::clamp(int32_t(across * density / 254), 1, 8192), std::clamp(int32_t(down * density / 254), 1, 8192)};
}

int32_t PrinterSettings::resolution() const
{
	// 64 MB of pixels is the most a bitmap holds: 300 dots to an inch fit up to somewhat more than a Legal sheet.
	const auto [across, down] = size();
	return int64_t(across) * down <= 2600 * 4000 ? 300 : 150;
}

std::vector<uint8_t> run_lengths(std::span<const uint8_t> bytes)
{
	std::vector<uint8_t> packed;
	for (size_t at = 0; at < bytes.size();) {
		size_t run = 1;
		while (run < 128 && at + run < bytes.size() && bytes[at + run] == bytes[at])
			++run;
		if (run >= 3) {
			packed.push_back(uint8_t(257 - run));
			packed.push_back(bytes[at]);
			at += run;
			continue;
		}
		// Bytes as they are, up to where three alike begin.
		size_t end = at + run;
		while (end < bytes.size() && end - at < 128 && !(end + 2 < bytes.size() && bytes[end] == bytes[end + 1] && bytes[end] == bytes[end + 2]))
			++end;
		packed.push_back(uint8_t(end - at - 1));
		packed.insert(packed.end(), bytes.begin() + ptrdiff_t(at), bytes.begin() + ptrdiff_t(end));
		at = end;
	}
	packed.push_back(128);
	return packed;
}

void PrintedDocument::add_page(std::span<const uint8_t> pixels, int32_t width, int32_t height, int32_t resolution)
{
	Sheet sheet{width, height, resolution, 0, 0, 0, 0, true, {}};
	int32_t left = width, right = 0, top = height, bottom = 0;
	for (int32_t row = 0; row < height; ++row)
		for (int32_t column = 0; column < width; ++column) {
			const uint8_t *pixel = pixels.data() + (size_t(row) * size_t(width) + size_t(column)) * 4;
			if ((pixel[0] & pixel[1] & pixel[2]) == 0xff)
				continue;
			left = std::min(left, column);
			right = std::max(right, column + 1);
			top = std::min(top, row);
			bottom = row + 1;
			sheet.grey = sheet.grey && pixel[0] == pixel[1] && pixel[1] == pixel[2];
		}
	if (left < right) {
		sheet.left = left;
		sheet.top = top;
		sheet.columns = right - left;
		sheet.rows = bottom - top;
		std::vector<uint8_t> samples;
		samples.reserve(size_t(sheet.columns) * size_t(sheet.rows) * (sheet.grey ? 1 : 3));
		for (int32_t row = top; row < bottom; ++row)
			for (int32_t column = left; column < right; ++column) {
				const uint8_t *pixel = pixels.data() + (size_t(row) * size_t(width) + size_t(column)) * 4;
				samples.push_back(pixel[2]);
				if (!sheet.grey) {
					samples.push_back(pixel[1]);
					samples.push_back(pixel[0]);
				}
			}
		sheet.image = run_lengths(samples);
	}
	sheets.push_back(std::move(sheet));
}
