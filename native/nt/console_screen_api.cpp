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
