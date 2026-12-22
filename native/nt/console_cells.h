#pragma once

#include <cstdint>
#include <vector>

namespace raven {

// One cell of a screen buffer. A character two cells wide fills the first and leaves the second as its `trailing` half.
struct ConsoleCell {
	char32_t character = U' ';
	uint16_t attribute = 7;
	bool trailing = false;
	// Whether the runtime knows what the cell shows: what was on the terminal before the program started cannot be read back.
	bool known = false;
	bool operator==(const ConsoleCell &) const = default;
};

struct ConsoleRectangle {
	int left, top, right, bottom;
	bool empty() const { return left > right || top > bottom; }
	bool contains(int column, int row) const { return column >= left && column <= right && row >= top && row <= bottom; }
};

ConsoleRectangle intersection(const ConsoleRectangle &first, const ConsoleRectangle &second);

// What a screen buffer shows, cell by cell. Rows and columns outside it are left alone by every call.
class ConsoleCells {
public:
	void resize(int columns, int rows);
	int columns() const { return width; }
	int rows() const { return height; }
	ConsoleCell at(int column, int row) const;
	void put(int column, int row, const ConsoleCell &cell);
	// Blanks cells in reading order, from the first up to but not including the last.
	void erase(int first, int last, uint16_t attribute);
	// Moves the rows from `top` to `bottom` up by `lines`, down when negative; the rows uncovered are blank.
	void scroll(int top, int bottom, int lines, uint16_t attribute);
	// Moves the rest of a row from a column on right by `count` cells, left when negative.
	void shift(int column, int row, int count, uint16_t attribute);

private:
	int width = 0, height = 0;
	std::vector<ConsoleCell> cells;
};

}
