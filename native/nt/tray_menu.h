#pragma once

#include "tray_bus.h"
#include "tray_protocol.h"

#include <string>
#include <vector>

namespace raven {

// A menu as the desktop's tray draws it, exported at /Menu as com.canonical.dbusmenu. Entry 0 is the menu itself.
class TrayMenu {
public:
	struct Entry {
		uint16_t owner = 0, flags = 0;
		std::string label;
	};

	TrayMenu(const BusLibrary &bus, DBusConnection *connection) : bus(bus), connection(connection) {}
	// Some trays open no menu that has nothing in it: until the program gives one it holds `tip` alone.
	void rest(const std::string &tip);
	void show(std::vector<Entry> fresh);
	size_t size() const { return entries.size(); }
	bool chooses(uint32_t entry) const;
	// Answers a request about what the menu holds; false for one that is not.
	bool answer(DBusMessage *message, const std::string &member);
	void property(BusWriter &value, const std::string &name) const;

private:
	void describe(BusWriter &pairs, int32_t entry) const;
	void node(BusWriter &into, int32_t entry, int32_t depth) const;
	void changed();

	const BusLibrary &bus;
	DBusConnection *connection;
	std::vector<Entry> entries;
	uint32_t revision = 0;
};

// A label as dbusmenu marks its mnemonic, from the way Windows does; what follows a tab, the accelerator, is left out.
std::string tray_label(const std::string &text);

}
