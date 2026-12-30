#include "tray_menu.h"

namespace raven {

std::string tray_label(const std::string &text)
{
	std::string label;
	for (size_t at = 0; at < text.size() && text[at] != '\t'; ++at) {
		if (text[at] == '_') {
			label += "__";
		} else if (text[at] != '&') {
			label += text[at];
		} else if (at + 1 < text.size() && text[at + 1] == '&') {
			label += '&';
			++at;
		} else {
			label += '_';
		}
	}
	return label;
}

void TrayMenu::changed()
{
	++revision;
	auto *const signal = bus.new_signal("/Menu", "com.canonical.dbusmenu", "LayoutUpdated");
	if (!signal)
		return;
	BusWriter writer(bus, signal);
	writer.natural(revision);
	writer.number(0);
	bus.send(connection, signal, nullptr);
	bus.drop(signal);
}

void TrayMenu::rest(const std::string &tip)
{
	entries = {{0, tray_disabled, tray_label(tip.empty() ? " " : tip)}};
	changed();
}

void TrayMenu::show(std::vector<Entry> fresh)
{
	entries = std::move(fresh);
	changed();
}

bool TrayMenu::chooses(uint32_t entry) const
{
	return entry && entry <= entries.size() && !(entries[entry - 1].flags & (tray_disabled | tray_separator | tray_submenu));
}

}
