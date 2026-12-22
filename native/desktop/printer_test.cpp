#include "printer.h"

#include <cstring>
#include <iostream>
#include <stdexcept>

using namespace raven;

static void check(bool condition, const char *message)
{
	if (!condition)
		throw std::runtime_error(message);
}

static std::vector<uint8_t> unpack(std::span<const uint8_t> packed)
{
	std::vector<uint8_t> bytes;
	for (size_t at = 0; at < packed.size() && packed[at] != 128;) {
		const uint8_t length = packed[at++];
		if (length < 128) {
			bytes.insert(bytes.end(), packed.begin() + ptrdiff_t(at), packed.begin() + ptrdiff_t(at + length + 1));
			at += length + 1U;
		} else
			bytes.insert(bytes.end(), 257U - length, packed[at++]);
	}
	return bytes;
}

static void settings()
{
	PrinterSettings changed;
	changed.orientation = 2;
	changed.paper = 1;
	changed.copies = 3;
	for (const bool wide : {true, false}) {
		const auto mode = changed.mode("Office", wide);
		check(mode.size() == (wide ? 220 : 156) && mode[0] == 'O' && mode[wide ? 2 : 1] == 'f', "the mode does not name its printer");
		PrinterSettings read;
		check(read.merge(mode, wide) && read.orientation == 2 && read.paper == 1 && read.copies == 3 && read.duplex == 1, "a mode lost its settings");
		// With no field named, nothing in the structure counts.
		auto silent = mode;
		std::memset(silent.data() + (wide ? 72 : 40), 0, 4);
		check(read.merge(silent, wide) && PrinterSettings{}.merge(silent, wide) && read.copies == 3, "fields that are not named changed the settings");
	}
	check(!changed.merge(std::vector<uint8_t>(40), true), "a short mode was taken");
	check(changed.size() == std::array{2794, 2159} && changed.pixels() == std::array{3300, 2550}, "a turned Letter sheet has other sides");
	PrinterSettings large;
	large.paper = 8;
	check(large.resolution() == 150 && large.pixels()[0] == 1753, "an A3 sheet is not drawn with fewer dots");
}

static void packing()
{
	std::vector<uint8_t> bytes(1000, 0xff);
	bytes[3] = 1;
	bytes[4] = 2;
	bytes[500] = bytes[501] = 7;
	bytes.push_back(9);
	check(unpack(run_lengths(bytes)) == bytes && run_lengths(bytes).size() < 60, "runs of bytes do not come back");
	std::vector<uint8_t> varied;
	for (int index = 0; index < 400; ++index)
		varied.push_back(uint8_t(index * 7));
	check(unpack(run_lengths(varied)) == varied && unpack(run_lengths({})).empty(), "bytes that do not repeat do not come back");
}

static void pages()
{
	std::vector<uint8_t> sheet(30 * 20 * 4, 0xff);
	sheet[(5 * 30 + 4) * 4 + 1] = 0;
	PrintedDocument document;
	document.add_page(sheet, 30, 20, 300);
	document.add_page(std::vector<uint8_t>(30 * 20 * 4, 0xff), 30, 20, 300);
	const auto file = document.finish("Caf\xc3\xa9");
	const std::string text(file.begin(), file.end());
	const auto holds = [&text](const char *part) { return text.find(part) != std::string::npos; };
	check(text.starts_with("%PDF-1.4") && text.ends_with("%%EOF\n") && holds("/Count 2") && holds("/Title <FEFF00430061006600E9>"), "the document is no PDF file");
	check(holds("/MediaBox [0 0 7.20 4.80]") && holds("q 0.24 0 0 0.24 0.96 3.36 cm") && holds("/ColorSpace /DeviceRGB"), "the drawing lies elsewhere on its sheet");
	// The table says where each object starts.
	const auto table = std::stoul(text.substr(text.find("startxref\n") + 10));
	check(text.compare(table, 5, "xref\n") == 0, "the table is not where the file says");
	for (int number = 1; number <= 9; ++number) {
		const auto entry = text.find('\n', table + 5) + 1 + size_t(number) * 20;
		check(text.compare(std::stoul(text.substr(entry, 10)), 7, std::to_string(number) + " 0 obj") == 0, "an object is not where the table says");
	}
}

int main()
{
	try {
		settings();
		packing();
		pages();
	} catch (const std::exception &error) {
		std::cerr << error.what() << '\n';
		return 1;
	}
	return 0;
}
