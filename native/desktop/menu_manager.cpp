#include "windows.h"
#include "nt/text.h"

#include <algorithm>
#include <cstring>
#include <utility>

namespace raven {

uint32_t menu_item_state(const DesktopMenuItem &item)
{
	return item.state | item.type | (item.bitmap_item && !item.texted ? 4U : 0U);
}

namespace {

constexpr uint32_t by_position = 0x400, popup_flag = 0x10;
constexpr uint32_t type_bitmap = 4, type_owner_draw = 0x100, type_radio = 0x200, type_separator = 0x800, type_right_justify = 0x4000;
// The bits an item's type has, and those programs may give it (two more of the system's own); and those of its state.
constexpr uint32_t type_mask = 0x6b64, type_given = type_mask | 0x30000, state_given = 0x108b;
constexpr uint32_t state_grayed = 3, state_disabled = 2, state_checked = 8, state_hilite = 0x80, state_default = 0x1000;

// MENUITEMINFOW: size, mask, type, state, id, submenu, bitmaps, item data, type data, length, item bitmap.
struct ItemInfo {
	uint32_t size = 0, mask = 0, type = 0, state = 0, id = 0;
	uint64_t submenu = 0, bitmap_checked = 0, bitmap_unchecked = 0, data = 0, type_data = 0;
	uint32_t length = 0;
	uint64_t bitmap_item = 0;
};

// Where the fields after the five leading words sit: a 32-bit program packs its handles and pointers in 4 bytes, a 64-bit one aligns
// them to 8.
struct ItemLayout {
	size_t width, submenu, bitmap_checked, bitmap_unchecked, data, type_data, length, bitmap_item, size;
};

ItemLayout item_layout(const ApiCall &call)
{
	return call.pointer_width() == 4 ? ItemLayout{4, 20, 24, 28, 32, 36, 40, 44, 48} : ItemLayout{8, 24, 32, 40, 48, 56, 64, 72, 80};
}

ItemInfo read_item_info(ApiCall &call, uint64_t address)
{
	const auto layout = item_layout(call);
	const auto bytes = call.read(address, layout.size);
	ItemInfo info;
	std::memcpy(&info.size, bytes.data(), 4);
	std::memcpy(&info.mask, bytes.data() + 4, 4);
	std::memcpy(&info.type, bytes.data() + 8, 4);
	std::memcpy(&info.state, bytes.data() + 12, 4);
	std::memcpy(&info.id, bytes.data() + 16, 4);
	std::memcpy(&info.submenu, bytes.data() + layout.submenu, layout.width);
	std::memcpy(&info.bitmap_checked, bytes.data() + layout.bitmap_checked, layout.width);
	std::memcpy(&info.bitmap_unchecked, bytes.data() + layout.bitmap_unchecked, layout.width);
	std::memcpy(&info.data, bytes.data() + layout.data, layout.width);
	std::memcpy(&info.type_data, bytes.data() + layout.type_data, layout.width);
	std::memcpy(&info.length, bytes.data() + layout.length, 4);
	std::memcpy(&info.bitmap_item, bytes.data() + layout.bitmap_item, layout.width);
	return info;
}

// What an item was given as its type, text and bitmap settles what it is: one with nothing to show and nobody to draw it is a separator, and
// a separator can never be chosen.
void settle(DesktopMenuItem &item)
{
	if (!(item.type & (type_owner_draw | type_separator)) && !item.texted && !item.bitmap_item)
		item.type = type_separator;
	if (item.type & type_separator)
		item.state |= state_grayed;
}

void set_text(DesktopMenuItem &item, ApiCall &call, uint64_t text)
{
	item.text = text ? call.wide(text, 4096) : std::u16string();
	item.texted = text != 0;
}

// The type and what goes with it in one argument: a bitmap, or text; what is only drawn by the program or separates keeps what there was.
void set_type(DesktopMenuItem &item, ApiCall &call, uint32_t type, uint64_t data)
{
	item.type = type & type_mask;
	if (type & type_bitmap) {
		item.bitmap_item = data;
		set_text(item, call, 0);
	} else if (!(type & (type_separator | type_owner_draw))) {
		item.bitmap_item = 0;
		set_text(item, call, data);
	}
}

void write_item_info(ApiCall &call, uint64_t address, const ItemInfo &info)
{
	const auto layout = item_layout(call);
	std::vector<uint8_t> bytes(layout.size);
	std::memcpy(bytes.data(), &info.size, 4);
	std::memcpy(bytes.data() + 4, &info.mask, 4);
	std::memcpy(bytes.data() + 8, &info.type, 4);
	std::memcpy(bytes.data() + 12, &info.state, 4);
	std::memcpy(bytes.data() + 16, &info.id, 4);
	std::memcpy(bytes.data() + layout.submenu, &info.submenu, layout.width);
	std::memcpy(bytes.data() + layout.bitmap_checked, &info.bitmap_checked, layout.width);
	std::memcpy(bytes.data() + layout.bitmap_unchecked, &info.bitmap_unchecked, layout.width);
	std::memcpy(bytes.data() + layout.data, &info.data, layout.width);
	std::memcpy(bytes.data() + layout.type_data, &info.type_data, layout.width);
	std::memcpy(bytes.data() + layout.length, &info.length, 4);
	std::memcpy(bytes.data() + layout.bitmap_item, &info.bitmap_item, layout.width);
	call.write(address, std::span<const uint8_t>(bytes.data(), std::min<size_t>(info.size ? info.size : layout.size, layout.size)));
}

}

void NativeWindows::register_menu_api(ApiRegistry &registry)
{
	const auto locate = [this](uint64_t menu, uint32_t id, uint32_t flags) { return objects.find_item(menu, id, flags & by_position); };
	// What AppendMenu, InsertMenu and ModifyMenu give an item. A popup that is no menu leaves an item without one, and the error says so.
	const auto fill_item = [this](ApiCall &call, DesktopMenuItem &item, uint32_t flags, uint64_t id, uint64_t data) {
		item.state = flags & (state_grayed | state_checked | state_hilite);
		item.id = uint32_t(id);
		if (flags & popup_flag) {
			item.submenu = objects.menu(id) ? id : 0;
			if (!item.submenu)
				call.set_last_error(1401);
		}
		set_type(item, call, flags, data);
		if (flags & type_owner_draw)
			item.data = data;
		settle(item);
	};
	const auto adopt = [this](uint64_t parent, const DesktopMenuItem &item) {
		if (item.submenu)
			if (auto *child = objects.edit_menu(item.submenu))
				child->parent = parent;
	};
	registry.add("CreateMenu", 0, [this](ApiCall &call) {
		const auto handle = objects.add(DesktopMenu{});
		if (!handle) {
			call.fail(8);
			return;
		}
		call.ret(handle);
	});
	registry.add("CreatePopupMenu", 0, [this](ApiCall &call) {
		const auto handle = objects.add(DesktopMenu{});
		if (!handle) {
			call.fail(8);
			return;
		}
		call.ret(handle);
	});
	registry.add("AppendMenuW", 4, [this, fill_item, adopt](ApiCall &call) {
		if (!objects.menu(call[0])) {
			call.fail(1401);
			return;
		}
		DesktopMenuItem item{};
		fill_item(call, item, call.u32(1), call[2], call[3]);
		objects.edit_menu(call[0])->items.push_back(item);
		adopt(call[0], item);
		call.ret(1);
	});
	registry.add("InsertMenuW", 5, [this, locate, fill_item, adopt](ApiCall &call) {
		auto *menu = objects.edit_menu(call[0]);
		if (!menu) {
			call.fail(1401);
			return;
		}
		const uint32_t flags = call.u32(2);
		DesktopMenuItem item{};
		fill_item(call, item, flags, call[3], call[4]);
		// The item goes before the one named, in whichever menu holds it; past the end, or before a command no menu has, it goes last.
		uint64_t target = call[0];
		size_t position = menu->items.size();
		if (const auto where = locate(call[0], call.u32(1), flags); where.found) {
			target = where.menu;
			menu = objects.edit_menu(target);
			position = where.index;
		}
		menu->items.insert(menu->items.begin() + ptrdiff_t(position), item);
		adopt(target, item);
		call.ret(1);
	});
	// A submenu that another one, or none, takes the place of goes with everything in it.
	const auto let_go = [this](uint64_t previous, const DesktopMenuItem &item, uint64_t holder) {
		if (!previous || previous == item.submenu || previous == holder)
			return;
		if (auto *old = objects.edit_menu(previous); old && old->parent == holder) {
			old->parent = 0;
			objects.erase(previous);
		}
	};
	registry.add("ModifyMenuW", 5, [this, locate, fill_item, adopt, let_go](ApiCall &call) {
		const uint32_t flags = call.u32(2);
		const auto where = locate(call[0], call.u32(1), flags);
		if (!where.found) {
			call.fail(1456);
			return;
		}
		// Without MF_POPUP the item keeps its submenu and only its text, look and id change, as on Windows, where programs rewrite a
		// submenu's title this way.
		auto &item = objects.edit_menu(where.menu)->items[where.index];
		const auto previous = item.submenu;
		// Replacing an item's text, bitmap or owner keeps its placement at the right edge of the menu bar; only a new MF_HELP adds it.
		const uint32_t placed = item.type & type_right_justify;
		fill_item(call, item, flags, call[3], call[4]);
		if (!(item.type & type_separator))
			item.type |= placed;
		const auto now = item;
		adopt(where.menu, now);
		let_go(previous, now, where.menu);
		call.ret(1);
	});
	const auto remove = [this, locate](ApiCall &call, bool destroy) {
		const auto where = locate(call[0], call.u32(1), call.u32(2));
		if (!where.found) {
			if (!objects.menu(call[0]))
				call.set_last_error(1401);
			call.ret(0);
			return;
		}
		auto *menu = objects.edit_menu(where.menu);
		const auto item = menu->items[where.index];
		menu->items.erase(menu->items.begin() + ptrdiff_t(where.index));
		if (item.submenu) {
			if (auto *child = objects.edit_menu(item.submenu))
				child->parent = 0;
			if (destroy)
				objects.erase(item.submenu);
		}
		call.ret(1);
	};
	registry.add("DeleteMenu", 3, [remove](ApiCall &call) { remove(call, true); });
	registry.add("RemoveMenu", 3, [remove](ApiCall &call) { remove(call, false); });
	registry.add("EnableMenuItem", 3, [this, locate](ApiCall &call) {
		const uint32_t flags = call.u32(2);
		const auto where = locate(call[0], call.u32(1), flags);
		if (!where.found) {
			if (!objects.menu(call[0]))
				call.set_last_error(1401);
			call.ret(UINT32_MAX);
			return;
		}
		auto &item = objects.edit_menu(where.menu)->items[where.index];
		const uint32_t previous = item.state & state_grayed;
		item.state = (item.state & ~state_grayed) | (flags & state_grayed);
		call.ret(previous);
	});
	registry.add("CheckMenuRadioItem", 5, [this, locate](ApiCall &call) {
		// The group is the items of the menu holding the first one whose positions, or by command whose ids, lie from first to last; the
		// call succeeds when the one to check is among them.
		const uint32_t flags = call.u32(4), from = call.u32(1), to = call.u32(2), wanted = call.u32(3);
		const auto first = locate(call[0], from, flags);
		auto *menu = first.found && from <= to ? objects.edit_menu(first.menu) : nullptr;
		bool done = false, any = false;
		for (size_t index = 0; menu && index < menu->items.size(); ++index) {
			auto &item = menu->items[index];
			const uint32_t key = flags & by_position ? uint32_t(index) : item.id;
			if (key < from || key > to || (item.type & type_separator) || (!(flags & by_position) && item.submenu))
				continue;
			const bool selected = key == wanted;
			item.state = selected ? item.state | state_checked : item.state & ~state_checked;
			if (selected)
				item.type |= type_radio;
			any = true;
			done = done || selected;
		}
		if (!any) {
			call.fail(1456);
			return;
		}
		call.ret(done ? 1 : 0);
	});
	// One item of a menu is its default (MFS_DEFAULT), drawn bold and chosen by a double click; -1 leaves the menu without one.
	registry.add("SetMenuDefaultItem", 3, [this, locate](ApiCall &call) {
		auto *menu = objects.edit_menu(call[0]);
		if (!menu) {
			call.fail(1401);
			return;
		}
		const auto where = call.u32(1) == UINT32_MAX ? MenuPlace{} : locate(call[0], call.u32(1), call.u32(2) ? by_position : 0);
		if (call.u32(1) != UINT32_MAX && (!where.found || where.menu != call[0])) {
			call.ret(0);
			return;
		}
		for (auto &item : menu->items)
			item.state &= ~state_default;
		if (where.found)
			menu->items[where.index].state |= state_default;
		call.ret(1);
	});
	registry.add("GetMenuDefaultItem", 3, [this](ApiCall &call) {
		const auto *menu = objects.menu(call[0]);
		if (!menu) {
			call.fail(1401);
			call.ret(UINT32_MAX);
			return;
		}
		for (size_t index = 0; index < menu->items.size(); ++index) {
			const auto &item = menu->items[index];
			// GMDI_USEDISABLED (1) admits a disabled default item.
			if (!(item.state & state_default) || ((item.state & state_disabled) && !(call.u32(2) & 1)))
				continue;
			call.ret(call.u32(1) ? index : item.id);
			return;
		}
		call.ret(UINT32_MAX);
	});
	registry.add("GetMenuState", 3, [this, locate](ApiCall &call) {
		const auto where = locate(call[0], call.u32(1), call.u32(2));
		if (!where.found) {
			if (!objects.menu(call[0]))
				call.set_last_error(1401);
			call.ret(UINT32_MAX);
			return;
		}
		const auto &item = objects.menu(where.menu)->items[where.index];
		uint32_t value = menu_item_state(item);
		if (item.submenu) {
			const auto *child = objects.menu(item.submenu);
			value = (value & 0xff) | popup_flag | (uint32_t(child ? child->items.size() : 0) << 8);
		}
		call.ret(value);
	});
	registry.add("GetMenuStringW", 5, [this, locate](ApiCall &call) {
		const auto where = locate(call[0], call.u32(1), call.u32(4));
		if (!where.found) {
			if (call[2] && call.i32(3) > 0)
				call.put_wide(call[2], {}, size_t(call.i32(3)));
			call.fail(objects.menu(call[0]) ? 1456 : 87);
			return;
		}
		const auto &text = objects.menu(where.menu)->items[where.index].text;
		const int32_t capacity = call.i32(3);
		if (!capacity || !call[2]) {
			call.ret(text.size());
			return;
		}
		call.put_wide(call[2], text.substr(0, size_t(capacity) - 1), size_t(capacity));
		call.ret(std::min<size_t>(text.size(), size_t(capacity) - 1));
	});
	registry.add("GetMenu", 1, [this](ApiCall &call) {
		const auto *window = std::as_const(objects).window(call[0]);
		if (!window) {
			call.fail(1400);
			return;
		}
		// A child window keeps its control identifier in the menu slot, which is what GetMenu reports for it.
		call.ret(window->parent ? window->child_id : window->menu);
	});
	registry.add("SetMenuItemBitmaps", 5, [this, locate](ApiCall &call) {
		const auto where = locate(call[0], call.u32(1), call.u32(2));
		if (!where.found) {
			call.fail(1456);
			return;
		}
		auto &item = objects.edit_menu(where.menu)->items[where.index];
		item.bitmap_unchecked = call[3];
		item.bitmap_checked = call[4];
		call.ret(1);
	});
	// A structure is right when its size is that of this version or of the one before the last field, the type is not asked for in both ways at
	// once, and no bit is unknown; the bitmaps the system has go up to 11.
	const auto check_item = [this](ApiCall &call, const ItemInfo &info, bool given) {
		const size_t size = item_layout(call).size;
		if ((info.size != size && info.size != size - call.pointer_width()) || info.mask & ~0x1ffU || (info.mask & 0x10 && info.mask & 0x1c0))
			return false;
		if (!given)
			return true;
		if ((info.mask & 0x110 && info.type & ~type_given) || (info.mask & 0x100 && info.type & type_bitmap) || (info.mask & 1 && info.state & ~state_given))
			return false;
		const auto small = call.pointer_width() == 4 ? int64_t(int32_t(uint32_t(info.bitmap_item))) : int64_t(info.bitmap_item);
		if (info.mask & 0x80 && (small < -1 || small > 11) && !std::as_const(objects).bitmap(info.bitmap_item))
			return false;
		return !(info.mask & 4) || !info.submenu || objects.menu(info.submenu);
	};
	const auto to_item = [](ApiCall &call, const ItemInfo &info, DesktopMenuItem &item) {
		if (info.mask & 0x100) item.type = info.type & type_mask;
		if (info.mask & 0x10) set_type(item, call, info.type, info.type_data);
		if (info.mask & 0x40) set_text(item, call, info.type_data);
		if (info.mask & 0x80) item.bitmap_item = info.bitmap_item;
		if (info.mask & 1) item.state = info.state;
		if (info.mask & 2) item.id = info.id;
		if (info.mask & 4) item.submenu = info.submenu;
		if (info.mask & 8) {
			item.bitmap_checked = info.bitmap_checked;
			item.bitmap_unchecked = info.bitmap_unchecked;
		}
		if (info.mask & 0x20) item.data = info.data;
		settle(item);
	};
	registry.add("InsertMenuItemW", 4, [this, locate, check_item, to_item, adopt](ApiCall &call) {
		const auto info = call[3] ? read_item_info(call, call[3]) : ItemInfo{};
		if (!check_item(call, info, true)) {
			call.fail(87);
			return;
		}
		auto *menu = objects.edit_menu(call[0]);
		if (!menu) {
			call.fail(1401);
			return;
		}
		// As InsertMenu: before the item named, wherever it is, otherwise last.
		uint64_t target = call[0];
		size_t position = menu->items.size();
		if (const auto where = locate(call[0], call.u32(1), call.u32(2) ? by_position : 0); where.found) {
			target = where.menu;
			menu = objects.edit_menu(target);
			position = where.index;
		}
		DesktopMenuItem item{};
		to_item(call, info, item);
		menu->items.insert(menu->items.begin() + ptrdiff_t(position), item);
		adopt(target, item);
		call.ret(1);
	});
	registry.add("SetMenuItemInfoW", 4, [this, locate, check_item, to_item, adopt, let_go](ApiCall &call) {
		const auto info = call[3] ? read_item_info(call, call[3]) : ItemInfo{};
		if (!check_item(call, info, true)) {
			call.fail(87);
			return;
		}
		const auto where = locate(call[0], call.u32(1), call.u32(2) ? by_position : 0);
		if (!where.found) {
			call.fail(objects.menu(call[0]) ? 1456 : 1401);
			return;
		}
		auto &item = objects.edit_menu(where.menu)->items[where.index];
		const auto previous = item.submenu;
		to_item(call, info, item);
		const auto now = item;
		adopt(where.menu, now);
		let_go(previous, now, where.menu);
		call.ret(1);
	});
	registry.add("GetMenuItemInfoW", 4, [this, locate, check_item](ApiCall &call) {
		auto info = call[3] ? read_item_info(call, call[3]) : ItemInfo{};
		if (!check_item(call, info, false)) {
			call.fail(87);
			return;
		}
		const auto where = locate(call[0], call.u32(1), call.u32(2) ? by_position : 0);
		if (!where.found) {
			call.fail(objects.menu(call[0]) ? 1456 : 1401);
			return;
		}
		const auto &item = objects.menu(where.menu)->items[where.index];
		if (info.mask & 0x100) info.type = item.type;
		if (info.mask & 0x10) {
			info.type = item.type | (item.bitmap_item ? type_bitmap : 0);
			info.bitmap_item = item.bitmap_item;
		}
		if (info.mask & 1) info.state = item.state;
		if (info.mask & 2) info.id = item.id;
		// The submenu field is written even when nobody asks for it: it is then empty.
		info.submenu = info.mask & 4 ? item.submenu : 0;
		if (info.mask & 8) {
			info.bitmap_checked = item.bitmap_checked;
			info.bitmap_unchecked = item.bitmap_unchecked;
		}
		if (info.mask & 0x20) info.data = item.data;
		if (info.mask & 0x80) info.bitmap_item = item.bitmap_item;
		const auto length = uint32_t(item.text.size());
		if (info.mask & 0x10 && info.type & (type_bitmap | type_separator | type_owner_draw)) {
			info.type_data = item.bitmap_item;
			info.length = length;
		} else if (info.mask & 0x50) {
			const uint32_t room = info.length;
			if (!info.type_data || !room) {
				info.type_data = 0;
				info.length = length;
			} else {
				info.length = std::min(length, room - 1);
				call.put_wide(info.type_data, item.text.substr(0, info.length), room);
				if (info.mask & 0x10 && !info.length)
					info.type_data = 0;
			}
		}
		write_item_info(call, call[3], info);
		call.ret(1);
	});
	// MENUINFO: size, mask, style, largest height, background brush, help id, the program's own value.
	registry.add("GetMenuInfo", 2, [this](ApiCall &call) {
		const auto *menu = objects.menu(call[0]);
		const size_t width = call.pointer_width(), size = width == 4 ? 28 : 40;
		if (!menu || call.load<uint32_t>(call[1]) != size) {
			call.fail(menu ? 87 : 1401);
			return;
		}
		const uint32_t mask = call.load<uint32_t>(call[1] + 4);
		if (mask & 0x10) call.store<uint32_t>(call[1] + 8, menu->style);
		if (mask & 1) call.store<uint32_t>(call[1] + 12, menu->max_height);
		if (mask & 2) call.store_pointer(call[1] + 16, menu->background);
		if (mask & 4) call.store<uint32_t>(call[1] + 16 + width, menu->help);
		if (mask & 8) call.store_pointer(call[1] + size - width, menu->data);
		call.ret(1);
	});
	registry.add("SetMenuInfo", 2, [this](ApiCall &call) {
		const size_t width = call.pointer_width(), size = width == 4 ? 28 : 40;
		if (!objects.menu(call[0]) || call.load<uint32_t>(call[1]) != size) {
			call.fail(objects.menu(call[0]) ? 87 : 1401);
			return;
		}
		const uint32_t mask = call.load<uint32_t>(call[1] + 4);
		// The styles are the six highest bits.
		if (mask & 0x10 && call.load<uint32_t>(call[1] + 8) & 0x03ffffffU) {
			call.fail(87);
			return;
		}
		std::vector<uint64_t> wanted{call[0]};
		for (size_t at = 0; at < wanted.size() && at < 10000; ++at) {
			auto *menu = objects.edit_menu(wanted[at]);
			if (!menu)
				continue;
			if (mask & 0x10) menu->style = call.load<uint32_t>(call[1] + 8);
			if (mask & 1) menu->max_height = call.load<uint32_t>(call[1] + 12);
			if (mask & 2) menu->background = call.load_pointer(call[1] + 16);
			if (mask & 4) menu->help = call.load<uint32_t>(call[1] + 16 + width);
			if (mask & 8) menu->data = call.load_pointer(call[1] + size - width);
			// MIM_APPLYTOSUBMENUS.
			if (mask & 0x80000000U)
				for (const auto &item : menu->items)
					if (item.submenu)
						wanted.push_back(item.submenu);
		}
		call.ret(1);
	});
	// HiliteMenuItem(window, menu, item, flags): an item of the menu bar lights up, or no longer does.
	registry.add("HiliteMenuItem", 4, [this, locate](ApiCall &call) {
		const auto where = locate(call[1], call.u32(2), call.u32(3));
		if (!where.found) {
			call.fail(1456);
			return;
		}
		auto &item = objects.edit_menu(where.menu)->items[where.index];
		item.state = (item.state & ~state_hilite) | (call.u32(3) & state_hilite);
		call.ret(1);
	});
	registry.add("GetMenuCheckMarkDimensions", 0, [](ApiCall &call) { call.ret(15 | 15 << 16); });
	// CopyAcceleratorTable(table, entries, count): how many entries there are when no place for them is given, else how many were copied.
	for (const char *name : {"CopyAcceleratorTableW", "CopyAcceleratorTableA"})
		registry.add(name, 3, [this](ApiCall &call) {
			const auto *table = objects.accelerators(call[0]);
			if (!table) {
				call.fail(1403);
				return;
			}
			const size_t count = call[1] ? std::min(table->size(), size_t(std::max(call.i32(2), 0))) : table->size();
			for (size_t index = 0; call[1] && index < count; ++index) {
				const uint16_t words[] = {(*table)[index].flags, (*table)[index].key, (*table)[index].command};
				call.write(call[1] + index * 6, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(words), 6));
			}
			call.ret(count);
		});
	registry.add("GetMenuBarInfo", 4, [this](ApiCall &call) {
		const auto *window = std::as_const(objects).window(call[0]);
		if (!window || !window->menu) {
			call.fail(window ? 1401 : 1400);
			return;
		}
		const auto layout = frame_layout(*window);
		const int32_t values[4] = {window->outer.left + layout.menu_bar.left, window->outer.top + layout.menu_bar.top,
			window->outer.left + layout.menu_bar.right, window->outer.top + layout.menu_bar.bottom};
		// The menu, its window and the bits of the focus follow the rectangle, at the width of the program's handles.
		const size_t pointer = call.pointer_width(), handles = pointer == 8 ? 24 : 20;
		std::vector<uint8_t> bytes(handles + 3 * pointer);
		const uint32_t size = uint32_t(bytes.size());
		std::memcpy(bytes.data(), &size, 4);
		std::memcpy(bytes.data() + 4, values, 16);
		std::memcpy(bytes.data() + handles, &window->menu, pointer);
		const uint64_t owner = call[0];
		std::memcpy(bytes.data() + handles + pointer, &owner, pointer);
		call.write(call[3], bytes);
		call.ret(1);
	});
	// The title bar on the screen, and the state of the bar and of its buttons: one the window does not have is invisible.
	registry.add("GetTitleBarInfo", 2, [this](ApiCall &call) {
		const auto *window = std::as_const(objects).window(call[0]);
		if (!window) {
			call.fail(1400);
			return;
		}
		if (!call[1] || call.load<uint32_t>(call[1]) != 44) {
			call.fail(87);
			return;
		}
		constexpr uint32_t invisible = 0x8000, unavailable = 1, focusable = 0x100000;
		const auto layout = frame_layout(*window);
		const auto button = [&](const DesktopRect &place, bool enabled) {
			return place.right <= place.left ? invisible : enabled ? 0U : unavailable;
		};
		const int32_t box[] = {window->outer.left + layout.caption.left, window->outer.top + layout.caption.top, window->outer.left + layout.caption.right,
			window->outer.top + layout.caption.bottom};
		// The bar, a place nothing uses, the minimize, maximize, help and close buttons.
		const uint32_t states[] = {focusable | (layout.caption_height ? 0 : invisible), 0, button(layout.minimize, window->style & 0x20000U),
			button(layout.maximize, window->style & 0x10000U), invisible, button(layout.close, true)};
		for (size_t index = 0; index < std::size(box); ++index)
			call.store<int32_t>(call[1] + 4 + index * 4, box[index]);
		for (size_t index = 0; index < std::size(states); ++index)
			call.store<uint32_t>(call[1] + 20 + index * 4, states[index]);
		call.ret(1);
	});
	registry.add("CreateAcceleratorTableW", 2, [this](ApiCall &call) {
		const int32_t count = call.i32(1);
		if (!call[0] || count <= 0 || count > 1024) {
			call.fail(87);
			return;
		}
		std::vector<DesktopAccelerator> table;
		const auto bytes = call.read(call[0], size_t(count) * 6);
		for (int32_t index = 0; index < count; ++index) {
			const uint8_t *entry = bytes.data() + size_t(index) * 6;
			uint16_t key, command;
			std::memcpy(&key, entry + 2, 2);
			std::memcpy(&command, entry + 4, 2);
			table.push_back({entry[0], key, command});
		}
		const auto handle = objects.add_accelerators(std::move(table));
		if (!handle)
			call.fail(8);
		else
			call.ret(handle);
	});
	registry.add("DestroyAcceleratorTable", 1, [this](ApiCall &call) { call.ret(objects.remove_accelerators(call[0])); });
}

}
