#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace raven {

// An entry of a menu the desktop's tray draws; owners are numbered from 1 and come before what is in them, 0 is the menu itself. The
// flags are those of tray_protocol.h.
struct TrayMenuItem {
	uint16_t owner = 0, flags = 0;
	std::u16string text;
	uint32_t command = 0;
};

// How the window manager hands the menu of an icon in the notification area to the desktop's tray.
struct TrayLink {
	// Whether the tray waits for the menu the program opens now; answering ends the wait.
	std::function<bool()> wanted;
	std::function<void(const std::vector<TrayMenuItem> &)> show;
	// Nothing while the menu is open; then the number of the entry chosen, or 0 when it closed without one.
	std::function<std::optional<uint32_t>()> answer;
};

}
