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

void TrayMenu::describe(BusWriter &pairs, int32_t entry) const
{
	const auto submenu = [&] { pairs.entry("children-display", "s", [](BusWriter &value) { value.text("submenu"); }); };
	if (!entry) {
		submenu();
		return;
	}
	const auto &item = entries[size_t(entry) - 1];
	if (item.flags & tray_separator) {
		pairs.entry("type", "s", [](BusWriter &value) { value.text("separator"); });
		return;
	}
	pairs.entry("label", "s", [&](BusWriter &value) { value.text(item.label); });
	if (item.flags & tray_disabled)
		pairs.entry("enabled", "b", [](BusWriter &value) { value.boolean(false); });
	if (item.flags & (tray_checked | tray_radio)) {
		pairs.entry("toggle-type", "s", [&](BusWriter &value) { value.text(item.flags & tray_radio ? "radio" : "checkmark"); });
		pairs.entry("toggle-state", "i", [&](BusWriter &value) { value.number(item.flags & tray_checked ? 1 : 0); });
	}
	if (item.flags & tray_submenu)
		submenu();
}

// (ia{sv}av): the entry, what it looks like, and as many levels of what it holds as were asked for, all of them for -1.
void TrayMenu::node(BusWriter &into, int32_t entry, int32_t depth) const
{
	into.inside('r', nullptr, [&](BusWriter &fields) {
		fields.number(entry);
		fields.inside('a', "{sv}", [&](BusWriter &pairs) { describe(pairs, entry); });
		fields.inside('a', "v", [&](BusWriter &children) {
			// An owner comes before what is in it, so no entry can hold itself.
			for (size_t index = size_t(entry); depth && index < entries.size(); ++index)
				if (entries[index].owner == entry)
					children.inside('v', "(ia{sv}av)", [&](BusWriter &child) { node(child, int32_t(index) + 1, depth - 1); });
		});
	});
}

void TrayMenu::property(BusWriter &value, const std::string &name) const
{
	if (name == "Version")
		value.natural(3);
	else if (name == "IconThemePath")
		value.inside('a', "s", [](BusWriter &) {});
	else
		value.text(name == "Status" ? "normal" : "ltr");
}

bool TrayMenu::answer(DBusMessage *message, const std::string &member)
{
	BusPosition position{};
	const bool any = bus.read(message, &position);
	auto *const reply = member == "GetLayout" || member == "GetGroupProperties" || member == "GetProperty" ? bus.new_reply(message) : nullptr;
	if (!reply)
		return false;
	BusWriter writer(bus, reply);
	const auto number = [&](int32_t otherwise) {
		int32_t value = otherwise;
		if (any && bus.kind(&position) == 'i') {
			bus.get(&position, &value);
			bus.next(&position);
		}
		return value;
	};
	const auto known = [&](int32_t entry) { return entry >= 0 && size_t(entry) <= entries.size(); };
	if (member == "GetLayout") {
		const auto entry = number(0), depth = number(-1);
		writer.natural(revision);
		node(writer, known(entry) ? entry : 0, known(entry) ? depth : 0);
	} else if (member == "GetGroupProperties") {
		// Every property of the entries named, or of all of them for none.
		std::vector<int32_t> wanted;
		BusPosition list{};
		if (any && bus.kind(&position) == 'a')
			for (bus.enter(&position, &list); bus.kind(&list) == 'i'; bus.next(&list))
				bus.get(&list, &wanted.emplace_back());
		for (size_t entry = 0; wanted.empty() && entry <= entries.size(); ++entry)
			wanted.push_back(int32_t(entry));
		writer.inside('a', "(ia{sv})", [&](BusWriter &all) {
			for (const auto entry : wanted)
				if (known(entry))
					all.inside('r', nullptr, [&](BusWriter &one) {
						one.number(entry);
						one.inside('a', "{sv}", [&](BusWriter &pairs) { describe(pairs, entry); });
					});
		});
	} else {
		const auto entry = number(0);
		writer.inside('v', "s", [&](BusWriter &value) { value.text(entry > 0 && known(entry) ? entries[size_t(entry) - 1].label : std::string()); });
	}
	bus.send(connection, reply, nullptr);
	bus.drop(reply);
	return true;
}

}
