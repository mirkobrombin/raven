#pragma once

#include <cstdint>

namespace raven {

// What the runtime and the process that shows its icons tell each other, a message at a time over a socket of their own. The process
// runs outside the confinement, so it trusts nothing it reads.
enum class TrayAsk : uint32_t { show = 1, remove, menu };

// Followed by the picture (width * height * 4 bytes: alpha, red, green, blue), the program's name, the tip, and the menu's entries. A menu
// without entries ends the wait for one.
struct TrayRequest {
	TrayAsk kind;
	uint32_t icon, width, height, program, tip, entries;
};

// Followed by its text in UTF-8, as Windows writes it. Entries are numbered from 1 in the order they come; an owner comes before what is
// in it, and 0 is the menu itself.
struct TrayMenuEntry {
	uint16_t owner, flags;
	uint32_t length;
};
constexpr uint16_t tray_separator = 1, tray_disabled = 2, tray_checked = 4, tray_radio = 8, tray_submenu = 16;

enum class TrayTold : uint32_t { activated = 1, middle, menu_wanted, chosen, closed };

// The place on the screen, where the tray tells one, or the entry chosen. A menu wanted at tray_drawn is one the tray draws itself: the
// program's entries go to it, and what was chosen comes back.
struct TrayAnswer {
	TrayTold kind;
	uint32_t icon;
	int32_t x, y;
	uint32_t entry;
};

constexpr int32_t tray_drawn = INT32_MIN;
constexpr uint32_t tray_largest_picture = 64, tray_most_icons = 64, tray_most_entries = 500, tray_message = 1 << 16;

}
