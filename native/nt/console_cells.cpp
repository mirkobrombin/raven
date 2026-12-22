#include "console_cells.h"

#include <algorithm>

namespace raven {

ConsoleRectangle intersection(const ConsoleRectangle &first, const ConsoleRectangle &second)
{
	return {std::max(first.left, second.left), std::max(first.top, second.top), std::min(first.right, second.right), std::min(first.bottom, second.bottom)};
}

void ConsoleCells::resize(int columns, int rows)
{
	if (columns == width && rows == height)
		return;
	std::vector<ConsoleCell> resized(size_t(columns) * size_t(rows));
	for (int row = 0; row < std::min(rows, height); ++row)
		for (int column = 0; column < std::min(columns, width); ++column)
			resized[size_t(row * columns + column)] = cells[size_t(row * width + column)];
	cells = std::move(resized);
	width = columns;
	height = rows;
}

ConsoleCell ConsoleCells::at(int column, int row) const
{
	return column < 0 || row < 0 || column >= width || row >= height ? ConsoleCell{} : cells[size_t(row * width + column)];
}

void ConsoleCells::put(int column, int row, const ConsoleCell &cell)
{
	if (column >= 0 && row >= 0 && column < width && row < height)
		cells[size_t(row * width + column)] = cell;
}

void ConsoleCells::erase(int first, int last, uint16_t attribute)
{
	first = std::clamp(first, 0, width * height);
	last = std::clamp(last, first, width * height);
	std::fill(cells.begin() + first, cells.begin() + last, ConsoleCell{U' ', attribute, false, true});
}

void ConsoleCells::scroll(int top, int bottom, int lines, uint16_t attribute)
{
	top = std::max(top, 0);
	bottom = std::min(bottom, height - 1);
	if (!lines || top > bottom)
		return;
	const int count = bottom - top + 1, moved = std::min(lines < 0 ? -lines : lines, count);
	const auto begin = cells.begin() + top * width, end = cells.begin() + (bottom + 1) * width;
	if (lines > 0) {
		std::move(begin + moved * width, end, begin);
		erase((bottom + 1 - moved) * width, (bottom + 1) * width, attribute);
	} else {
		std::move_backward(begin, end - moved * width, end);
		erase(top * width, (top + moved) * width, attribute);
	}
}

void ConsoleCells::shift(int column, int row, int count, uint16_t attribute)
{
	if (!count || column < 0 || row < 0 || column >= width || row >= height)
		return;
	const int moved = std::min(count < 0 ? -count : count, width - column), first = row * width + column, end = (row + 1) * width;
	if (count > 0) {
		std::move_backward(cells.begin() + first, cells.begin() + end - moved, cells.begin() + end);
		erase(first, first + moved, attribute);
	} else {
		std::move(cells.begin() + first + moved, cells.begin() + end, cells.begin() + first);
		erase(end - moved, end, attribute);
	}
}

}
