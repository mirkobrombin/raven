#include "output_layout.h"

#include <algorithm>
#include <cmath>
#include <optional>

namespace raven {

static bool overlap(const DesktopRect &one, const DesktopRect &other)
{
	return one.left < other.right && other.left < one.right && one.top < other.bottom && other.top < one.bottom;
}

// Where an output begins along an edge it shares with a placed one: at the place of the edge where it begins, as far before the edge as it
// begins before it, or ending where the edge ends.
static int32_t along(int32_t first, int32_t last, int32_t length, double density, int32_t placed_first, int32_t placed_last, int32_t start,
	int32_t end, double placed_density)
{
	if (first != placed_first && last == placed_last)
		return end - length;
	const int32_t offset = first - placed_first;
	return start + int32_t(std::lround(offset * (offset > 0 ? placed_density : density)));
}

// The place of an output that touches a placed one.
static std::optional<DesktopRect> beside(const ScaledOutput &output, const ScaledOutput &placed, const DesktopRect &at)
{
	const auto &units = output.units, &known = placed.units;
	const bool level = units.top < known.bottom && known.top < units.bottom, upright = units.left < known.right && known.left < units.right;
	int32_t left, top;
	if (level && (units.left == known.right || units.right == known.left)) {
		left = units.left == known.right ? at.right : at.left - output.width;
		top = along(units.top, units.bottom, output.height, output.density, known.top, known.bottom, at.top, at.bottom, placed.density);
	} else if (upright && (units.top == known.bottom || units.bottom == known.top)) {
		top = units.top == known.bottom ? at.bottom : at.top - output.height;
		left = along(units.left, units.right, output.width, output.density, known.left, known.right, at.left, at.right, placed.density);
	} else {
		return std::nullopt;
	}
	return DesktopRect{left, top, left + output.width, top + output.height};
}

std::vector<DesktopRect> lay_out(std::span<const ScaledOutput> outputs)
{
	std::vector<DesktopRect> places(outputs.size());
	std::vector<size_t> placed, left;
	for (size_t index = 0; index < outputs.size(); ++index)
		(index ? left : placed).push_back(index);
	if (!outputs.empty())
		places[0] = {0, 0, outputs[0].width, outputs[0].height};
	while (!left.empty()) {
		std::optional<DesktopRect> place;
		auto next = left.begin();
		for (auto candidate = left.begin(); !place && candidate != left.end(); ++candidate)
			for (const auto known : placed)
				if ((place = beside(outputs[*candidate], outputs[known], places[known]))) {
					next = candidate;
					break;
				}
		const auto &output = outputs[*next];
		if (!place) {
			// It touches none: it is as far from the first one as in units.
			const auto x = int32_t(std::lround((output.units.left - outputs[0].units.left) * outputs[0].density));
			const auto y = int32_t(std::lround((output.units.top - outputs[0].units.top) * outputs[0].density));
			place = DesktopRect{x, y, x + output.width, y + output.height};
		}
		if (std::any_of(placed.begin(), placed.end(), [&](size_t known) {
				return overlap(*place, places[known]) && !overlap(output.units, outputs[known].units);
			})) {
			int32_t end = 0;
			for (const auto known : placed)
				end = std::max(end, places[known].right);
			place = DesktopRect{end, place->top, end + output.width, place->bottom};
		}
		places[*next] = *place;
		placed.push_back(*next);
		left.erase(next);
	}
	return places;
}

}
