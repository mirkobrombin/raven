#include "tray_item.h"

#include <algorithm>
#include <unistd.h>

namespace raven {

using namespace std::chrono_literals;

namespace {

constexpr const char *item_interface = "org.kde.StatusNotifierItem", *menu_interface = "com.canonical.dbusmenu", *watcher = "org.kde.StatusNotifierWatcher";
constexpr const char *item_properties[] = {"Category", "Id", "Title", "Status", "WindowId", "IconName", "IconPixmap", "OverlayIconName",
	"AttentionIconName", "ToolTip", "ItemIsMenu", "Menu"};
constexpr const char *menu_properties[] = {"Version", "TextDirection", "Status", "IconThemePath"};
constexpr int method_call = 1, signal_kind = 4;

std::string kept(const char *text)
{
	return text ? text : "";
}

const char *signature_of(const std::string &name)
{
	return name == "WindowId" ? "i" : name == "IconPixmap" ? "a(iiay)" : name == "ToolTip" ? "(sa(iiay)ss)" : name == "ItemIsMenu" ? "b" :
		name == "Menu" ? "o" : name == "Version" ? "u" : name == "IconThemePath" ? "as" : "s";
}

}

TrayItem::TrayItem(const BusLibrary &bus, uint32_t number, Look first, Tell tell) :
	bus(bus), look(std::move(first)), tell(std::move(tell)), connection(bus.connect(0, nullptr)), menu(bus, connection)
{
	if (!connection)
		return;
	bus.set_exit(connection, false);
	name = "org.kde.StatusNotifierItem-" + std::to_string(::getpid()) + "-" + std::to_string(number);
	// The tray may start after the program, or start again: it then has to be told of the icon.
	bus.add_match(connection, "type='signal',sender='org.freedesktop.DBus',member='NameOwnerChanged',arg0='org.kde.StatusNotifierWatcher'", nullptr);
	if (bus.request_name(connection, name.c_str(), 4, nullptr) != 1 || !bus.descriptor(connection, &bus_descriptor)) {
		bus.close(connection);
		bus.release(connection);
		connection = nullptr;
		return;
	}
	menu.rest(look.tip);
	enter_tray();
}

TrayItem::~TrayItem()
{
	for (auto *const message : waiting)
		bus.drop(message);
	if (!connection)
		return;
	bus.close(connection);
	bus.release(connection);
}

void TrayItem::enter_tray()
{
	auto *const call = bus.new_call(watcher, "/StatusNotifierWatcher", watcher, "RegisterStatusNotifierItem");
	BusWriter(bus, call).text(name);
	reply(call);
}

// Sends a message and lets it go.
void TrayItem::reply(DBusMessage *message)
{
	if (!message)
		return;
	bus.send(connection, message, nullptr);
	bus.flush(connection);
	bus.drop(message);
}

void TrayItem::signal(const char *what)
{
	reply(bus.new_signal("/StatusNotifierItem", item_interface, what));
}

void TrayItem::change(Look fresh)
{
	const bool picture = fresh.picture != look.picture, tip = fresh.tip != look.tip;
	look = std::move(fresh);
	if (picture)
		signal("NewIcon");
	if (tip) {
		signal("NewToolTip");
		signal("NewTitle");
	}
}

}
