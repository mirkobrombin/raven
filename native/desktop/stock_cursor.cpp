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
