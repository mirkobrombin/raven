#include "api.h"
#include "gdi.h"
#include "mapping.h"
#include "metafile.h"
#include "nt/api.h"
#ifdef RAVEN_SKIA
#include "graphics/canvas.h"
#endif

#include <algorithm>
#include <bit>
#include <cmath>
#include <utility>

// The smaller state of a context, and what follows from it: text spacing, the miter limit, the stock colours, palettes, visibility and the
// regions painted with the context's own brush.

namespace raven {

namespace {

constexpr uint32_t clr_invalid = 0xffffffff;

#ifdef RAVEN_SKIA
// The path a stroke of the pen covers, as figures that do not cross, whatever the fill mode.
std::vector<Figure> widened(const std::vector<Figure> &figures, const DesktopPen &pen, float miter_limit)
{
	std::vector<float> path, area, simple;
	for (const auto &figure : figures) {
		const bool closed = figure.size() > 2 && figure.front() == figure.back();
		for (size_t i = 0; i < figure.size() - closed; ++i) {
			path.push_back(i ? 1 : 0);
			path.push_back(float(figure[i][0]));
			path.push_back(float(figure[i][1]));
		}
		if (closed)
			path.push_back(4);
	}
	// Round ends and corners, as geometric pens draw them here.
	const float stroke[] = {float(std::max(pen.width, 1)), 2, 2, 2, miter_limit, 0, 0};
	uint32_t fill = 0, simple_fill = 0;
	if (!canvas::widen(path, 1, stroke, area, fill) || !canvas::combine(area, fill, {}, 0, 0, simple, simple_fill))
		throw uint32_t(1003);
	std::vector<Figure> result;
	const auto point = [&](size_t at) { return std::array<double, 2>{simple.at(at), simple.at(at + 1)}; };
	for (size_t at = 0; at < simple.size();) {
		const auto verb = int(simple[at++]);
		if (verb == 0) {
			result.push_back({point(at)});
			at += 2;
		} else if (verb == 4) {
			if (!result.empty())
				result.back().push_back(result.back().front());
		} else if (result.empty()) {
			throw uint32_t(1003);
		} else if (verb == 1) {
			result.back().push_back(point(at));
			at += 2;
		} else {
			auto &figure = result.back();
			const auto from = figure.back();
			Figure curve{from};
			if (verb == 2) {
				// A quadratic curve as the cubic one it is.
				const auto middle = point(at), end = point(at + 2);
				curve.push_back({(from[0] + 2 * middle[0]) / 3, (from[1] + 2 * middle[1]) / 3});
				curve.push_back({(end[0] + 2 * middle[0]) / 3, (end[1] + 2 * middle[1]) / 3});
				curve.push_back(end);
				at += 4;
			} else {
				for (int i = 0; i < 3; ++i, at += 2)
					curve.push_back(point(at));
			}
			const auto lines = flatten_curves(curve);
			figure.insert(figure.end(), lines.begin() + 1, lines.end());
		}
	}
	for (auto &figure : result)
		if (figure.size() > 1 && figure.front() != figure.back())
			figure.push_back(figure.front());
	return result;
}
#endif

}
