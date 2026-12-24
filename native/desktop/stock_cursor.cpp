#include "stock_cursor.h"

#include <algorithm>
#include <map>
#include <string_view>

namespace raven {

namespace {

struct Drawing {
	uint32_t identifier, hotspot_x, hotspot_y;
	// White inside a black line, or black inside a white one.
	bool light;
	// The inside, a character a pixel; the line around it is worked out.
	std::string_view rows;
};

constexpr Drawing drawings[] = {
	// The arrow cursor.
	{32512, 0, 0, true,
		"#\n"
		"##\n"
		"###\n"
		"####\n"
		"#####\n"
		"######\n"
		"#######\n"
		"########\n"
		"#####\n"
		"## ##\n"
		"#  ##\n"
		"    ##\n"
		"    ##\n"},
	// The text cursor.
	{32513, 4, 8, false,
		"### ###\n"
		"   #\n"
		"   #\n"
		"   #\n"
		"   #\n"
		"   #\n"
		"   #\n"
		"   #\n"
		"   #\n"
		"   #\n"
		"   #\n"
		"   #\n"
		"   #\n"
		"   #\n"
		"### ###\n"},
	// The wait cursor.
	{32514, 6, 8, false,
		"###########\n"
		"###########\n"
		" #       #\n"
		" #       #\n"
		" # # # # #\n"
		"  # # # #\n"
		"   # # #\n"
		"    # #\n"
		"    # #\n"
		"   #   #\n"
		"  #  #  #\n"
		" #  # #  #\n"
		" # # # # #\n"
		" ## # # ##\n"
		"###########\n"
		"###########\n"},
	// The cross cursor.
	{32515, 9, 9, false,
		"        #\n"
		"        #\n"
		"        #\n"
		"        #\n"
		"        #\n"
		"        #\n"
		"        #\n"
		"        #\n"
		"#################\n"
		"        #\n"
		"        #\n"
		"        #\n"
		"        #\n"
		"        #\n"
		"        #\n"
		"        #\n"
		"        #\n"},
	// The up arrow cursor.
	{32516, 5, 0, false,
		"    #\n"
		"   ###\n"
		"  #####\n"
		" #######\n"
		"#########\n"
		"   ###\n"
		"   ###\n"
		"   ###\n"
		"   ###\n"
		"   ###\n"
		"   ###\n"
		"   ###\n"
		"   ###\n"
		"   ###\n"
		"   ###\n"
		"   ###\n"},
	// The size northwest to southeast cursor.
	{32642, 7, 7, false,
		"#####\n"
		"###\n"
		"####\n"
		"# ###\n"
		"#  ###\n"
		"    ###\n"
		"     ###\n"
		"      ###\n"
		"       ###  #\n"
		"        ### #\n"
		"         ####\n"
		"          ###\n"
		"        #####\n"},
	// The size northeast to southwest cursor.
	{32643, 7, 7, false,
		"        #####\n"
		"          ###\n"
		"         ####\n"
		"        ### #\n"
		"       ###  #\n"
		"      ###\n"
		"     ###\n"
		"    ###\n"
		"#  ###\n"
		"# ###\n"
		"####\n"
		"###\n"
		"#####\n"},
	// The size west to east cursor.
	{32644, 8, 4, false,
		"   #       #\n"
		"  ##       ##\n"
		" #############\n"
		"###############\n"
		" #############\n"
		"  ##       ##\n"
		"   #       #\n"},
	// The size north to south cursor.
	{32645, 4, 8, false,
		"   #\n"
		"  ###\n"
		" #####\n"
		"#######\n"
		"  ###\n"
		"  ###\n"
		"  ###\n"
		"  ###\n"
		"  ###\n"
		"  ###\n"
		"  ###\n"
		"#######\n"
		" #####\n"
		"  ###\n"
		"   #\n"},
	// The size all cursor.
	{32646, 9, 9, false,
		"        #\n"
		"       ###\n"
		"      #####\n"
		"        #\n"
		"        #\n"
		"        #\n"
		"  #     #     #\n"
		" ##     #     ##\n"
		"#################\n"
		" ##     #     ##\n"
		"  #     #     #\n"
		"        #\n"
		"        #\n"
		"        #\n"
		"      #####\n"
		"       ###\n"
		"        #\n"},
	// The no cursor.
	{32648, 9, 9, false,
		"      #####\n"
		"    #########\n"
		"   ###########\n"
		"  ###       ###\n"
		" #####       ###\n"
		" ## ###       ##\n"
		"###  ###      ###\n"
		"###   ###     ###\n"
		"###    ###    ###\n"
		"###     ###   ###\n"
		"###      ###  ###\n"
		" ##       ### ##\n"
		" ###       #####\n"
		"  ###       ###\n"
		"   ###########\n"
		"    #########\n"
		"      #####\n"},
	// The hand cursor.
	{32649, 6, 0, true,
		"     ##\n"
		"     ##\n"
		"     ##\n"
		"     ##\n"
		"     ## ##\n"
		"     ## ## ##\n"
		"     ## ## ## ##\n"
		" ##  ## ## ## ##\n"
		" ### ###########\n"
		"  ##############\n"
		"   #############\n"
		"   #############\n"
		"    ###########\n"
		"    ###########\n"
		"     #########\n"
		"     #########\n"
		"     #########\n"},
	// The starting cursor.
	{32650, 0, 0, true,
		"#\n"
		"##\n"
		"###        #######\n"
		"####        #   #\n"
		"#####       # # #\n"
		"######       # #\n"
		"#######      # #\n"
		"########    # # #\n"
		"#####       ## ##\n"
		"## ##      #######\n"
		"#  ##\n"
		"    ##\n"
		"    ##\n"},
	// The help cursor.
	{32651, 0, 0, true,
		"#\n"
		"##\n"
		"###         ####\n"
		"####       ##  ##\n"
		"#####          ##\n"
		"######        ##\n"
		"#######      ##\n"
		"########     ##\n"
		"#####\n"
		"## ##        ##\n"
		"#  ##        ##\n"
		"    ##\n"
		"    ##\n"},
};

constexpr uint32_t side = 32;

DesktopIcon draw(const Drawing &drawing)
{
	DesktopIcon icon{};
	icon.shared = icon.cursor = true;
	icon.hotspot_x = drawing.hotspot_x;
	icon.hotspot_y = drawing.hotspot_y;
	icon.system = drawing.identifier;
	std::array<bool, side * side> inside{};
	// One pixel from the corner, which leaves the line its place.
	uint32_t x = 1, y = 1;
	for (const char pixel : drawing.rows) {
		if (pixel == '\n') {
			x = 1;
			++y;
			continue;
		}
		inside[y * side + x++] = pixel == '#';
	}
	const auto beside = [&](uint32_t column, uint32_t row) {
		for (uint32_t at_y = row ? row - 1 : 0; at_y <= std::min(row + 1, side - 1); ++at_y)
			for (uint32_t at_x = column ? column - 1 : 0; at_x <= std::min(column + 1, side - 1); ++at_x)
				if (inside[at_y * side + at_x])
					return true;
		return false;
	};
	auto &image = icon.image;
	image.color = {side, side, std::vector<uint8_t>(side * side * 4)};
	image.and_mask.resize(side * side);
	for (uint32_t row = 0; row < side; ++row)
		for (uint32_t column = 0; column < side; ++column) {
			const size_t at = row * side + column;
			const bool shown = beside(column, row);
			image.and_mask[at] = !shown;
			if (inside[at] == drawing.light && shown)
				std::fill_n(&image.color.rgba[at * 4], 3, uint8_t(255));
			image.color.rgba[at * 4 + 3] = shown ? 255 : 0;
		}
	return icon;
}

}

const DesktopIcon &stock_cursor(uint32_t identifier)
{
	static const auto cursors = [] {
		std::map<uint32_t, DesktopIcon> drawn;
		for (const auto &drawing : drawings)
			drawn.emplace(drawing.identifier, draw(drawing));
		// The obsolete size and icon cursors look like the ones that replaced them.
		drawn.emplace(32640, drawn.at(32646));
		return drawn;
	}();
	const auto found = cursors.find(identifier);
	return found == cursors.end() ? cursors.at(32512) : found->second;
}

}
