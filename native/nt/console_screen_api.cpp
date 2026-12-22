#include "console_handles.h"

#include <algorithm>
#include <cstring>
#include <vector>

// The console functions that read and write a screen buffer cell by cell.

namespace raven {

namespace {

constexpr uint16_t leading_half = 0x100, trailing_half = 0x200, half_bits = leading_half | trailing_half;

struct Cell {
	int column, row;
};

// A COORD argument arrives as one word: the column in the low half, the row in the high half.
Cell cell_of(uint32_t word) { return {int16_t(word & 0xffff), int16_t(word >> 16)}; }

ConsoleRectangle load_rectangle(ApiCall &call, uint64_t address)
{
	return {call.load<int16_t>(address), call.load<int16_t>(address + 2), call.load<int16_t>(address + 4), call.load<int16_t>(address + 6)};
}

void store_rectangle(ApiCall &call, uint64_t address, const ConsoleRectangle &rectangle)
{
	int at = 0;
	for (const int side : {rectangle.left, rectangle.top, rectangle.right, rectangle.bottom})
		call.store<int16_t>(address + uint64_t(at++) * 2, int16_t(side));
}

ConsoleRectangle whole_screen(const ConsoleCells &cells) { return {0, 0, cells.columns() - 1, cells.rows() - 1}; }

// CHAR_INFO: a character, or a byte in the code page, and its attribute.
void store_cell(uint8_t *record, const ConsoleCell &cell, bool wide, uint32_t page)
{
	const char16_t character = cell.character > 0xffff ? u'\ufffd' : char16_t(cell.character);
	uint16_t value = character;
	if (!wide) {
		const auto narrow = console_bytes(std::u16string_view(&character, 1), page);
		value = narrow.size() == 1 ? uint8_t(narrow[0]) : uint8_t('?');
	}
	const uint16_t attribute = uint16_t(cell.attribute | (cell.trailing ? trailing_half : wide && character_cells(cell.character) == 2 ? leading_half : 0));
	std::memcpy(record, &value, 2);
	std::memcpy(record + 2, &attribute, 2);
}

ConsoleCell load_cell(const uint8_t *record, bool wide, uint32_t page)
{
	uint16_t value, attribute;
	std::memcpy(&value, record, 2);
	std::memcpy(&attribute, record + 2, 2);
	if (!wide) {
		const char narrow = char(value);
		const auto text = console_text(std::string_view(&narrow, 1), page);
		value = text.empty() ? u'?' : text[0];
	}
	return {value, uint16_t(attribute & ~half_bits), (attribute & trailing_half) != 0, true};
}

// ReadConsoleOutput and WriteConsoleOutput(screen, buffer, size of the buffer, first cell in it, rectangle of the screen): the part of
// the rectangle that both the screen and the buffer have goes back in the last argument.
struct Transfer {
	ConsoleRectangle area;
	int stride;
	// Where the cell of the screen's corner would be in the buffer.
	int64_t origin;
	uint64_t at(int column, int row) const { return uint64_t(origin + int64_t(row) * stride + column) * 4; }
};

Transfer transfer_of(ApiCall &call, const ConsoleCells &cells)
{
	const auto size = cell_of(call.u32(2)), first = cell_of(call.u32(3));
	const auto wanted = load_rectangle(call, call[4]);
	const ConsoleRectangle held{wanted.left - first.column, wanted.top - first.row, wanted.left - first.column + size.column - 1,
		wanted.top - first.row + size.row - 1};
	return {intersection(intersection(wanted, held), whole_screen(cells)), size.column,
		int64_t(first.row - wanted.top) * size.column + first.column - wanted.left};
}

void read_output(ApiCall &call, int descriptor, bool wide)
{
	auto &console = TerminalConsole::instance();
	const auto &cells = console.cells(descriptor);
	const auto transfer = transfer_of(call, cells);
	for (int row = transfer.area.top; row <= transfer.area.bottom && !transfer.area.empty(); ++row) {
		std::vector<uint8_t> records(size_t(transfer.area.right - transfer.area.left + 1) * 4);
		for (int column = transfer.area.left; column <= transfer.area.right; ++column)
			store_cell(records.data() + size_t(column - transfer.area.left) * 4, cells.at(column, row), wide, console.output_code_page);
		call.write(call[1] + transfer.at(transfer.area.left, row), records);
	}
	store_rectangle(call, call[4], transfer.area);
	call.ret(1);
}

void write_output(ApiCall &call, int descriptor, bool wide)
{
	auto &console = TerminalConsole::instance();
	const auto transfer = transfer_of(call, console.cells(descriptor));
	std::vector<ConsoleCell> changed;
	for (int row = transfer.area.top; row <= transfer.area.bottom && !transfer.area.empty(); ++row) {
		const auto records = call.read(call[1] + transfer.at(transfer.area.left, row), size_t(transfer.area.right - transfer.area.left + 1) * 4);
		for (size_t at = 0; at < records.size(); at += 4) {
			auto cell = load_cell(records.data() + at, wide, console.output_code_page);
			// A character outside the basic plane comes as its two surrogates in two cells, which it fills.
			if (at && cell.character >= 0xdc00 && cell.character < 0xe000 && changed.back().character >= 0xd800 && changed.back().character < 0xdc00) {
				changed.back().character = 0x10000 + ((changed.back().character - 0xd800) << 10) + (cell.character - 0xdc00);
				cell.trailing = true;
			}
			changed.push_back(cell);
		}
	}
	const bool written = transfer.area.empty() || console.write_cells(descriptor, transfer.area, changed);
	store_rectangle(call, call[4], transfer.area);
	call.ret(written);
}

// The cells from one on, in reading order, that the calls on runs of characters or attributes reach; false for a start outside.
bool run_of(ApiCall &call, const ConsoleCells &cells, uint32_t place, uint32_t wanted, int &first, uint32_t &count)
{
	const auto start = cell_of(place);
	if (!whole_screen(cells).contains(start.column, start.row)) {
		call.fail(87);
		return false;
	}
	first = start.row * cells.columns() + start.column;
	count = std::min(wanted, uint32_t(cells.columns() * cells.rows() - first));
	return true;
}

void read_characters(ApiCall &call, int descriptor, bool wide)
{
	auto &console = TerminalConsole::instance();
	const auto &cells = console.cells(descriptor);
	int first;
	uint32_t count;
	if (!run_of(call, cells, call.u32(3), call.u32(2), first, count))
		return;
	std::vector<uint8_t> bytes(size_t(count) * (wide ? 2 : 1));
	for (uint32_t at = 0; at < count; ++at) {
		uint8_t record[4];
		store_cell(record, cells.at((first + int(at)) % cells.columns(), (first + int(at)) / cells.columns()), wide, console.output_code_page);
		std::memcpy(bytes.data() + size_t(at) * (wide ? 2 : 1), record, wide ? 2 : 1);
	}
	call.write(call[1], bytes);
	call.store<uint32_t>(call[4], count);
	call.ret(1);
}

// Draws a run of cells again in other colours: `colour` gives the one for each. Cells the runtime does not know keep theirs.
bool recolour(int descriptor, int first, uint32_t count, const auto &colour)
{
	auto &console = TerminalConsole::instance();
	const auto &cells = console.cells(descriptor);
	if (!count)
		return true;
	const int columns = cells.columns(), last = first + int(count) - 1;
	const ConsoleRectangle area{0, first / columns, columns - 1, last / columns};
	std::vector<ConsoleCell> changed;
	for (int at = area.top * columns; at < (area.bottom + 1) * columns; ++at) {
		auto cell = cells.at(at % columns, at / columns);
		if (at < first || at > last)
			cell.known = false;
		else
			cell.attribute = uint16_t(colour(uint32_t(at - first)) & ~half_bits);
		changed.push_back(cell);
	}
	return console.write_cells(descriptor, area, changed);
}

// ScrollConsoleScreenBuffer(screen, rectangle, clip, destination, fill): the rectangle moves to the destination and what it leaves is
// filled, all of it only inside the clip.
void scroll(ApiCall &call, int descriptor, bool wide)
{
	auto &console = TerminalConsole::instance();
	const auto &cells = console.cells(descriptor);
	const auto screen = whole_screen(cells);
	const auto source = load_rectangle(call, call[1]);
	const auto target = cell_of(call.u32(3));
	if (source.empty()) {
		call.fail(87);
		return;
	}
	const auto clip = call[2] ? intersection(load_rectangle(call, call[2]), screen) : screen;
	const ConsoleRectangle moved{target.column, target.row, target.column + source.right - source.left, target.row + source.bottom - source.top};
	const auto fill = load_cell(call.read(call[4], 4).data(), wide, console.output_code_page);
	const int lines = source.top - target.row;
	const auto kept = intersection(source, screen);
	const bool whole_rows = clip.left == 0 && clip.right == screen.right && clip.top == 0 && clip.bottom == screen.bottom &&
		source.left <= 0 && source.right >= screen.right && target.column == source.left;
	// Whole rows straight up or down with blanks behind them are the terminal's own scrolling, which moves what it shows even where the
	// runtime does not know it.
	if (whole_rows && lines && !kept.empty() && fill.character == U' ' && fill.attribute == console.attribute(descriptor)) {
		const auto region = intersection({0, std::min(kept.top, target.row), screen.right, std::max(kept.bottom, target.row + kept.bottom - kept.top)}, screen);
		call.ret(console.scroll(descriptor, int16_t(region.top), int16_t(region.bottom), lines));
		return;
	}
	const auto area = intersection({std::min(source.left, moved.left), std::min(source.top, moved.top), std::max(source.right, moved.right),
		std::max(source.bottom, moved.bottom)}, clip);
	std::vector<ConsoleCell> changed;
	for (int row = area.top; row <= area.bottom && !area.empty(); ++row)
		for (int column = area.left; column <= area.right; ++column) {
			ConsoleCell cell;
			if (moved.contains(column, row)) {
				cell = cells.at(column - moved.left + source.left, row - moved.top + source.top);
				cell.known = true;
			} else if (source.contains(column, row))
				cell = fill;
			changed.push_back(cell);
		}
	call.ret(area.empty() || console.write_cells(descriptor, area, changed));
}

}
