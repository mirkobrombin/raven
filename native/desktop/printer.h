#pragma once

#include "nt/sandbox.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace raven {

// A paper a printer takes, by its DMPAPER number, in tenths of a millimetre.
struct Paper {
	int16_t number;
	std::string name;
	int32_t width, height;
};
// The papers of every printer, and after them the forms programs added to the prefix.
std::vector<Paper> printer_papers();
// Where the added forms come from; their numbers begin at `first_own_paper`.
constexpr int16_t first_own_paper = 257;
void set_own_papers(std::function<std::vector<Paper>()> source);

// What DEVMODE says of a print job, with the printer's own choice for all a program leaves out.
struct PrinterSettings {
	int16_t orientation = 1, paper = 9, length = 0, width = 0, copies = 1, color = 2, duplex = 1, collate = 1;

	static constexpr size_t wide_size = 220, narrow_size = 156;
	// Takes the fields a DEVMODEW or DEVMODEA names in dmFields; false when it is too short to be one.
	bool merge(std::span<const uint8_t> mode, bool wide);
	std::vector<uint8_t> mode(const std::string &printer, bool wide) const;
	// The sheet as it is printed on, turned when the orientation is landscape, in tenths of a millimetre and in pixels.
	std::array<int32_t, 2> size() const;
	std::array<int32_t, 2> pixels() const;
	// Pixels to an inch: fewer on the sheets that would make too large a bitmap.
	int32_t resolution() const;
};

// The pages of a job as a PDF file: each one an image of what was drawn on it.
class PrintedDocument {
public:
	// BGRA rows from the top, `width` by `height` pixels, `resolution` of them to an inch.
	void add_page(std::span<const uint8_t> pixels, int32_t width, int32_t height, int32_t resolution);
	std::vector<uint8_t> finish(const std::string &title) const;
	size_t pages() const { return sheets.size(); }

private:
	struct Sheet {
		int32_t width, height, resolution;
		// The part of the sheet that is not white, and whether it has only greys.
		int32_t left, top, columns, rows;
		bool grey;
		std::vector<uint8_t> image;
	};
	std::vector<Sheet> sheets;
};

// Bytes packed as the RunLengthDecode filter of PDF unpacks them.
std::vector<uint8_t> run_lengths(std::span<const uint8_t> bytes);

// What a printer's device context prints on, shared by the memory contexts made compatible with it.
struct PrinterDevice {
	Sandbox::Printer printer;
	PrinterSettings settings;
	std::optional<PrintedDocument> document{};
	std::string title{};
	uint64_t abort_routine = 0;
	bool page_open = false;
};

std::optional<Sandbox::Printer> find_printer(std::u16string_view name);
// The printer behind a handle OpenPrinter gave.
std::optional<Sandbox::Printer> opened_printer(uint64_t handle);
// Whether a handle stands for the spooler itself, as OpenPrinter gives for no name.
bool opened_server(uint64_t handle);
// Hands a finished document to the printer's target, `copies` times; the number of the job, or 0 when it cannot be.
uint32_t print_document(const Sandbox::Printer &printer, std::vector<uint8_t> document, int copies);

class ApiRegistry;
class NativeRegistry;
void register_spooler_api(ApiRegistry &registry);
void register_spooler_lists(ApiRegistry &registry, NativeRegistry &hive);

}
