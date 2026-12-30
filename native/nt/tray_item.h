#pragma once

#include "tray_menu.h"

#include <chrono>
#include <functional>
#include <string>
#include <vector>

namespace raven {

// One icon: a connection of its own to the session bus, under a name the trays know it by.
class TrayItem {
public:
	using Clock = std::chrono::steady_clock;
	struct Look {
		uint32_t width = 0, height = 0;
		std::vector<uint8_t> picture;
		std::string program, tip;
		bool operator==(const Look &) const = default;
	};
	using Tell = std::function<void(TrayTold kind, int32_t x, int32_t y, uint32_t entry)>;

	TrayItem(const BusLibrary &bus, uint32_t number, Look look, Tell tell);
	~TrayItem();
	TrayItem(const TrayItem &) = delete;
	TrayItem &operator=(const TrayItem &) = delete;

	bool connected() const { return connection != nullptr; }
	int descriptor() const { return bus_descriptor; }
	void change(Look fresh);
	// The menu the program answered with; none when it has none to show.
	void show(std::vector<TrayMenu::Entry> entries);
	// Reads and answers what came.
	void serve();
	// When it has to look again although nothing comes.
	Clock::time_point due() const;

private:
	void handle(DBusMessage *message);
	bool ask(DBusMessage *message, const std::string &member);
	void property(DBusMessage *message, const std::string &member);
	void value(BusWriter &writer, const std::string &name) const;
	void menu_event(BusPosition &position);
	void want_menu(int32_t x, int32_t y);
	void answer_waiting(bool fresh);
	void enter_tray();
	void signal(const char *name);
	void reply(DBusMessage *message);

	const BusLibrary &bus;
	Look look;
	Tell tell;
	DBusConnection *connection;
	int bus_descriptor = -1;
	std::string name;
	TrayMenu menu;
	// The tray's question whether the menu is new, answered once the program gave it; and when the tray said the menu closed.
	std::vector<DBusMessage *> waiting;
	Clock::time_point made = Clock::now(), waits_until = Clock::time_point::max(), closes_at = Clock::time_point::max(), asked{};
	// Whether the menu shown is one the program waits on.
	bool live = false;
};

}
