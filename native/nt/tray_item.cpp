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

void TrayItem::value(BusWriter &writer, const std::string &asked_for) const
{
	const auto pictures = [&](BusWriter &array) {
		if (look.width)
			array.inside('r', nullptr, [&](BusWriter &picture) {
				picture.number(int32_t(look.width));
				picture.number(int32_t(look.height));
				picture.inside('a', "y", [&](BusWriter &bytes) { bytes.bytes(look.picture.data(), look.picture.size()); });
			});
	};
	if (asked_for == "WindowId")
		writer.number(0);
	else if (asked_for == "ItemIsMenu")
		writer.boolean(false);
	else if (asked_for == "Menu")
		writer.object("/Menu");
	else if (asked_for == "IconPixmap")
		writer.inside('a', "(iiay)", pictures);
	else if (asked_for == "ToolTip")
		writer.inside('r', nullptr, [&](BusWriter &tip) {
			tip.text("");
			tip.inside('a', "(iiay)", [](BusWriter &) {});
			tip.text(look.tip);
			tip.text("");
		});
	else
		writer.text(asked_for == "Category" ? "ApplicationStatus" : asked_for == "Status" ? "Active" : asked_for == "Id" ? look.program :
			asked_for == "Title" ? (look.tip.empty() ? look.program : look.tip) : "");
}

// Get and GetAll of org.freedesktop.DBus.Properties, for the item or its menu.
void TrayItem::property(DBusMessage *message, const std::string &member)
{
	std::string words[2];
	BusPosition position{};
	bool more = bus.read(message, &position);
	for (size_t index = 0; index < 2 && more && bus.kind(&position) == 's'; ++index) {
		const char *word = nullptr;
		bus.get(&position, &word);
		words[index] = kept(word);
		more = bus.next(&position);
	}
	const bool of_menu = words[0] == menu_interface;
	const auto write = [&](BusWriter &writer, const std::string &wanted) { of_menu ? menu.property(writer, wanted) : value(writer, wanted); };
	const auto each = [&](auto use) {
		if (of_menu)
			for (const char *const known : menu_properties) use(known);
		else if (words[0] == item_interface)
			for (const char *const known : item_properties) use(known);
	};
	if (member == "Get") {
		bool known = false;
		each([&](const char *candidate) { known = known || words[1] == candidate; });
		if (!known) {
			reply(bus.new_error(message, "org.freedesktop.DBus.Error.UnknownProperty", words[1].c_str()));
			return;
		}
		if (auto *const answer = bus.new_reply(message)) {
			BusWriter(bus, answer).inside('v', signature_of(words[1]), [&](BusWriter &writer) { write(writer, words[1]); });
			reply(answer);
		}
		return;
	}
	if (auto *const answer = bus.new_reply(message)) {
		BusWriter(bus, answer).inside('a', "{sv}", [&](BusWriter &pairs) {
			each([&](const char *wanted) { pairs.entry(wanted, signature_of(wanted), [&](BusWriter &writer) { write(writer, wanted); }); });
		});
		reply(answer);
	}
}

// Has the program open its menu: at the pointer's place, or for the tray to draw.
void TrayItem::want_menu(int32_t x, int32_t y)
{
	if (live)
		tell(TrayTold::closed, 0, 0, 0);
	live = false;
	closes_at = Clock::time_point::max();
	asked = Clock::now();
	tell(TrayTold::menu_wanted, x, y, 0);
}

// The tray asks before it opens the menu whether it has to read it again: it is told once the program gave its entries.
void TrayItem::answer_waiting(bool fresh)
{
	for (auto *const message : waiting) {
		if (auto *const answer = bus.new_reply(message)) {
			BusWriter writer(bus, answer);
			if (kept(bus.member(message)) == "AboutToShow") {
				writer.boolean(fresh);
			} else {
				writer.inside('a', "i", [&](BusWriter &changed) {
					if (fresh)
						changed.number(0);
				});
				writer.inside('a', "i", [](BusWriter &) {});
			}
			reply(answer);
		}
		bus.drop(message);
	}
	waiting.clear();
	waits_until = Clock::time_point::max();
}

void TrayItem::show(std::vector<TrayMenu::Entry> entries)
{
	live = !entries.empty();
	if (live)
		menu.show(std::move(entries));
	else
		menu.rest(look.tip);
	bus.flush(connection);
	answer_waiting(true);
}

// (isvu) of dbusmenu's Event: the entry, what happened to it, and two values the tray adds.
void TrayItem::menu_event(BusPosition &position)
{
	int32_t entry = 0;
	const char *word = nullptr;
	if (bus.kind(&position) != 'i')
		return;
	bus.get(&position, &entry);
	if (!bus.next(&position) || bus.kind(&position) != 's')
		return;
	bus.get(&position, &word);
	const auto event = kept(word);
	if (event == "clicked" && live && entry > 0 && menu.chooses(uint32_t(entry))) {
		live = false;
		closes_at = Clock::time_point::max();
		tell(TrayTold::chosen, 0, 0, uint32_t(entry));
	} else if (event == "closed" && !entry && live) {
		// Some trays tell of the choice only after the menu closed.
		closes_at = Clock::now() + 300ms;
	} else if (event == "opened" && !entry && Clock::now() - asked > 2s) {
		// A tray that opens the menu without asking first.
		want_menu(tray_drawn, tray_drawn);
	}
}

// Whether the message is kept, or already let go.
bool TrayItem::ask(DBusMessage *message, const std::string &member)
{
	BusPosition position{};
	const bool any = bus.read(message, &position);
	const auto number = [&] {
		int32_t value = 0;
		if (any && bus.kind(&position) == 'i') {
			bus.get(&position, &value);
			bus.next(&position);
		}
		return value;
	};
	const std::string of = kept(bus.interface(message));
	if (of == item_interface) {
		const int32_t x = number(), y = number();
		if (member == "Activate")
			tell(TrayTold::activated, x, y, 0);
		else if (member == "SecondaryActivate")
			tell(TrayTold::middle, x, y, 0);
		else if (member == "ContextMenu")
			want_menu(x, y);
		reply(bus.new_reply(message));
		return false;
	}
	if (member == "AboutToShow" || member == "AboutToShowGroup") {
		bool whole = member == "AboutToShow" && !number();
		BusPosition list{};
		if (member == "AboutToShowGroup" && any && bus.kind(&position) == 'a')
			for (bus.enter(&position, &list); bus.kind(&list) == 'i'; bus.next(&list)) {
				int32_t entry = 1;
				bus.get(&list, &entry);
				whole = whole || !entry;
			}
		waiting.push_back(message);
		// Trays read the menu once as the icon arrives: nobody opens it then.
		if (!whole || Clock::now() - made < 1s) {
			answer_waiting(false);
			return true;
		}
		if (waiting.size() == 1)
			want_menu(tray_drawn, tray_drawn);
		waits_until = Clock::now() + 1s;
		return true;
	}
	if (member == "Event" && any) {
		menu_event(position);
	} else if (member == "EventGroup" && any && bus.kind(&position) == 'a') {
		BusPosition list{}, event{};
		for (bus.enter(&position, &list); bus.kind(&list) == 'r'; bus.next(&list)) {
			bus.enter(&list, &event);
			menu_event(event);
		}
	}
	auto *const answer = bus.new_reply(message);
	if (answer && member == "EventGroup")
		BusWriter(bus, answer).inside('a', "i", [](BusWriter &) {});
	reply(answer);
	return false;
}

void TrayItem::handle(DBusMessage *message)
{
	const std::string of = kept(bus.interface(message)), member = kept(bus.member(message));
	if (bus.type(message) == signal_kind) {
		BusPosition position{};
		const char *owner = nullptr;
		if (member == "NameOwnerChanged" && bus.read(message, &position) && bus.next(&position) && bus.next(&position) && bus.kind(&position) == 's')
			bus.get(&position, &owner);
		if (owner && *owner)
			enter_tray();
	} else if (bus.type(message) == method_call) {
		if (of == "org.freedesktop.DBus.Properties" && (member == "Get" || member == "GetAll")) {
			property(message, member);
		} else if (of == item_interface || (of == menu_interface && !menu.answer(message, member))) {
			if (ask(message, member))
				return;
		} else if (of != menu_interface) {
			reply(bus.new_error(message, "org.freedesktop.DBus.Error.UnknownMethod", "no such method"));
		}
	}
	bus.drop(message);
}

TrayItem::Clock::time_point TrayItem::due() const
{
	return std::min(waits_until, closes_at);
}

void TrayItem::serve()
{
	if (Clock::now() >= waits_until)
		answer_waiting(false);
	if (Clock::now() >= closes_at) {
		closes_at = Clock::time_point::max();
		live = false;
		tell(TrayTold::closed, 0, 0, 0);
	}
	// A bus that is gone stays readable for ever.
	if (bus_descriptor >= 0 && !bus.read_write(connection, 0))
		bus_descriptor = -1;
	while (auto *const message = bus.pop(connection))
		handle(message);
	bus.flush(connection);
}

}
