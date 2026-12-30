#include "output_layout.h"

#include <iostream>

static int failed;

static void check(const std::vector<raven::ScaledOutput> &outputs, const std::vector<raven::DesktopRect> &expected, const char *message)
{
	const auto places = raven::lay_out(outputs);
	if (places == expected)
		return;
	++failed;
	std::cerr << message << ':';
	for (const auto &place : places)
		std::cerr << " (" << place.left << ' ' << place.top << ' ' << place.right << ' ' << place.bottom << ')';
	std::cerr << '\n';
}

int main()
{
	check({}, {}, "no output");
	check({{{0, 0, 1280, 720}, 1280, 720, 1}, {{1280, 100, 2080, 700}, 800, 600, 1}, {{-800, -50, 0, 550}, 800, 600, 1}},
		{{0, 0, 1280, 720}, {1280, 100, 2080, 700}, {-800, -50, 0, 550}}, "outputs without a scale stay where they are");
	check({{{0, 0, 1463, 823}, 2560, 1440, 1.75}, {{1463, 0, 3383, 1080}, 1920, 1080, 1}, {{3383, 0, 4407, 768}, 1024, 768, 1}},
		{{0, 0, 2560, 1440}, {2560, 0, 4480, 1080}, {4480, 0, 5504, 768}}, "a row begins after the pixels of a scaled output");
	check({{{0, 0, 1920, 1080}, 1920, 1080, 1}, {{-1920, 0, 0, 1080}, 3840, 2160, 2}, {{0, 1080, 1920, 2160}, 3840, 2160, 2}},
		{{0, 0, 1920, 1080}, {-3840, 0, 0, 2160}, {0, 1080, 3840, 3240}}, "scaled outputs on the left and below");
	check({{{0, 0, 1920, 1080}, 3840, 2160, 2}, {{1920, 360, 3200, 1080}, 1280, 720, 1}, {{-1280, 90, 0, 810}, 1280, 720, 1}},
		{{0, 0, 3840, 2160}, {3840, 1440, 5120, 2160}, {-1280, 180, 0, 900}}, "the edges that are level stay so");
	// Side by side below one with no scale: in pixels the first of them would reach under the second.
	check({{{0, 0, 2000, 1000}, 2000, 1000, 1}, {{0, 1000, 1000, 1500}, 2000, 1000, 2}, {{1000, 1000, 2000, 1500}, 1000, 500, 1}},
		{{0, 0, 2000, 1000}, {0, 1000, 2000, 2000}, {2000, 1000, 3000, 1500}}, "outputs do not overlap in pixels");
	return failed;
}
