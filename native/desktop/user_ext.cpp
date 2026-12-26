#include "windows.h"
#include "nt/shared_names.h"
#include "gdi.h"
#include "us_layout.h"
#include "nt/text.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <iostream>
#include <sys/mman.h>
#include <utility>

namespace raven {

namespace {

struct Rect {
	int32_t left, top, right, bottom;
};

Rect read_rect(ApiCall &call, uint64_t address)
{
	Rect rect;
	const auto bytes = call.read(address, 16);
	std::memcpy(&rect, bytes.data(), 16);
	return rect;
}

void write_rect(ApiCall &call, uint64_t address, const Rect &rect)
{
	call.write(address, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(&rect), 16));
}

std::u16string key_name(uint32_t vk)
{
	if (vk >= 'A' && vk <= 'Z') return std::u16string(1, char16_t(vk));
	if (vk >= '0' && vk <= '9') return std::u16string(1, char16_t(vk));
	if (vk >= 0x70 && vk <= 0x87) return u"F" + from_utf8(std::to_string(vk - 0x6f));
	switch (vk) {
	case 0x08: return u"Backspace";
	case 0x09: return u"Tab";
	case 0x0d: return u"Enter";
	case 0x10: return u"Shift";
	case 0x11: return u"Ctrl";
	case 0x12: return u"Alt";
	case 0x14: return u"Caps Lock";
	case 0x1b: return u"Esc";
	case 0x20: return u"Space";
	case 0x21: return u"Page Up";
	case 0x22: return u"Page Down";
	case 0x23: return u"End";
	case 0x24: return u"Home";
	case 0x25: return u"Left";
	case 0x26: return u"Up";
	case 0x27: return u"Right";
	case 0x28: return u"Down";
	case 0x2d: return u"Insert";
	case 0x2e: return u"Delete";
	case 0x90: return u"Num Lock";
	default: {
		const auto pair = key_characters(vk);
		return pair.first ? std::u16string(1, pair.first) : u"";
	}
	}
}

}

uint64_t NativeWindows::scratch_allocate(size_t size)
{
	constexpr size_t arena = 256 * 1024;
	if (!scratch_base)
		scratch_base = process.map_memory(arena, PROT_READ | PROT_WRITE);
	// A simple ring: handlers copy what they need out before the next call reuses the space.
	size = (size + 15) & ~size_t(15);
	if (size > arena)
		throw uint32_t(8);
	if (scratch_used + size > arena)
		scratch_used = 0;
	const auto address = scratch_base + scratch_used;
	scratch_used += size;
	return address;
}

bool NativeWindows::hook_applies(const Hook &hook) const
{
	return !hook.thread || hook.thread == environment.thread_id();
}

bool NativeWindows::has_hook(int32_t id) const
{
	return std::any_of(hooks.begin(), hooks.end(), [&](const Hook &hook) { return hook.id == id && hook_applies(hook); });
}

static bool sees_sent(int32_t id)
{
	return id == 4 || id == 12; // WH_CALLWNDPROC, WH_CALLWNDPROCRET
}

bool NativeWindows::sends_hooked() const
{
	return std::any_of(hooks.begin(), hooks.end(), [](const Hook &hook) { return sees_sent(hook.id); });
}

void NativeWindows::sent_hooks_changed(int32_t id)
{
	if (sees_sent(id))
		objects.touched_windows().overflow = true;
}

void NativeWindows::publish_hooks()
{
	if (!quiet_table)
		return;
	auto *table = quiet_table + hook_table_at;
	const uint32_t count = hooks.size() <= hook_entries ? uint32_t(hooks.size()) : uint32_t(hook_entries + 1);
	// Another guest thread may read the chain meanwhile: it finds no hooks, and so asks the runtime, until the entries are written.
	__atomic_store_n(reinterpret_cast<uint32_t *>(table), 0U, __ATOMIC_RELEASE);
	for (size_t index = 0; index < std::min<size_t>(hooks.size(), hook_entries); ++index) {
		auto *entry = table + 16 + index * hook_entry;
		std::memcpy(entry, &hooks[index].handle, 8);
		std::memcpy(entry + 8, &hooks[index].id, 4);
		std::memcpy(entry + 12, &hooks[index].thread, 4);
	}
	__atomic_store_n(reinterpret_cast<uint32_t *>(table), count, __ATOMIC_RELEASE);
}

// Runs the hook chain of one kind; `after` names the hook whose successors should run (CallNextHookEx).
uint64_t NativeWindows::call_hooks(int32_t id, int32_t code, uint64_t wparam, uint64_t lparam, uint64_t after)
{
	bool started = after == 0;
	for (const auto &hook : std::vector<Hook>(hooks)) {
		if (hook.id != id || !hook_applies(hook))
			continue;
		if (!started) {
			started = hook.handle == after;
			continue;
		}
		const uint64_t arguments[] = {uint64_t(uint32_t(code)), wparam, lparam};
		const auto me = environment.thread_id();
		const auto outer = std::exchange(running_hooks[me], hook.handle);
		const auto result = invoke(hook.procedure, arguments);
		if (outer)
			running_hooks[me] = outer;
		else
			running_hooks.erase(me);
		if (result.stop != NativeStop::returned)
			throw result;
		return result.value;
	}
	return 0;
}

void NativeWindows::show_sent(int32_t id, uint64_t handle, uint32_t message, uint64_t wparam, uint64_t lparam, uint64_t result)
{
	// CWPSTRUCT, and CWPRETSTRUCT with the answer in front of the same fields.
	const size_t width = process.mode() == NativeMode::x86 ? 4 : 8;
	std::vector<uint8_t> bytes;
	const auto add = [&](uint64_t value) { bytes.insert(bytes.end(), reinterpret_cast<const uint8_t *>(&value), reinterpret_cast<const uint8_t *>(&value) + width); };
	if (id == 12)
		add(result);
	add(lparam);
	add(wparam);
	add(message);
	add(handle);
	const auto at = scratch_allocate(bytes.size());
	process.write_memory(at, bytes);
	call_hooks(id, 0, 1, at);
}

void NativeWindows::caret_sync()
{
	if (!caret || !caret->window || !std::as_const(objects).window(caret->window))
		return;
	const bool want = caret->hidden <= 0 && objects.window_visible(caret->window);
	if (want == caret->drawn)
		return;
	if (caret->blank) {
		caret->drawn = want;
		return;
	}
	const auto dc = surface_dc(caret->window);
	auto *device = objects.dc(dc);
	if (!device)
		return;
	try {
		Painter painter(objects, *device);
		for (int32_t y = 0; y < caret->height; ++y)
			for (int32_t x = 0; x < caret->width; ++x)
				painter.plot(int64_t(caret->x) + x + device->origin_x, int64_t(caret->y) + y + device->origin_y, 0, 6);
		if (painter.changed())
			drawing(caret->window);
	} catch (const uint32_t &) {
		return;
	}
	caret->drawn = want;
}

void NativeWindows::caret_idle()
{
	if (!caret || caret->hidden > 0)
		return;
	const auto now = std::chrono::steady_clock::now();
	if (now < caret->next)
		return;
	// INFINITE keeps the caret from blinking.
	if (caret_blink == UINT32_MAX)
		return;
	caret->next = now + std::chrono::milliseconds(std::max(caret_blink, 50U));
	if (caret->blank) {
		caret->drawn = !caret->drawn;
		return;
	}
	// Blink: invert the rectangle in place without changing the show count.
	const auto dc = surface_dc(caret->window);
	auto *device = objects.dc(dc);
	if (!device)
		return;
	try {
		Painter painter(objects, *device);
		for (int32_t y = 0; y < caret->height; ++y)
			for (int32_t x = 0; x < caret->width; ++x)
				painter.plot(int64_t(caret->x) + x + device->origin_x, int64_t(caret->y) + y + device->origin_y, 0, 6);
		if (painter.changed())
			drawing(caret->window);
		caret->drawn = !caret->drawn;
	} catch (const uint32_t &) {
	}
}

void NativeWindows::track_pointer(uint64_t window)
{
	if (!tracking.window || !(tracking.flags & 2))
		return;
	// WM_MOUSELEAVE when the pointer moves out of the tracked window (children count as inside).
	if (window == tracking.window || objects.is_child(tracking.window, window))
		return;
	const auto tracked = tracking.window;
	tracking = {};
	if (std::as_const(objects).window(tracked))
		post(tracked, 0x2a3, 0, 0);
}

// WM_CLIPBOARDUPDATE to each listener still there.
void NativeWindows::register_ext_api(ApiRegistry &registry)
{
	// ---- DPI: one 96 dpi screen ----
	// AR_NOSENSOR: the output of a desktop session never rotates.
	registry.add("GetAutoRotationState", 1, [](ApiCall &call) {
		if (!call[0]) {
			call.ret(0);
			return;
		}
		call.store<uint32_t>(call[0], 0x10);
		call.ret(1);
	});
	registry.add("GetDpiForSystem", 0, [](ApiCall &call) { call.ret(96); });
	registry.add("GetSystemDpiForProcess", 1, [](ApiCall &call) { call.ret(96); });
	// The cursor position and the time of the message the thread last took from its queue, not those of now: a program that handles
	// its input late still learns where and when each event happened.
	registry.add("GetMessagePos", 0, [this](ApiCall &call) {
		const auto last=retrieved.find(environment.thread_id());
		const int32_t x=last!=retrieved.end() ? last->second.x : cursor_x,y=last!=retrieved.end() ? last->second.y : cursor_y;
		call.ret(uint32_t(uint16_t(x)) | (uint32_t(uint16_t(y)) << 16));
	});
	registry.add("GetMessageTime", 0, [this](ApiCall &call) {
		const auto last=retrieved.find(environment.thread_id());
		call.ret(last!=retrieved.end() ? last->second.time : 0);
	});
	registry.add("DragDetect", 3, [](ApiCall &call) { call.ret(0); });
	registry.add("SetWindowContextHelpId", 2, [this](ApiCall &call) {
		if (auto *window = objects.window(call[0])) {
			window->context_help = call.u32(1);
			call.ret(1);
		} else {
			call.fail(1400);
		}
	});
	registry.add("GetWindowContextHelpId", 1, [this](ApiCall &call) {
		if (const auto *window = std::as_const(objects).window(call[0]))
			call.ret(window->context_help);
		else
			call.fail(1400);
	});
	registry.add("SetMenuContextHelpId", 2, [this](ApiCall &call) {
		if (auto *menu = objects.edit_menu(call[0])) {
			menu->help = call.u32(1);
			call.ret(1);
		} else {
			call.fail(1401);
		}
	});
	registry.add("GetMenuContextHelpId", 1, [this](ApiCall &call) {
		if (const auto *menu = objects.menu(call[0]))
			call.ret(menu->help);
		else
			call.fail(1401);
	});
	// No WinHelp viewer comes with Windows any more, nor with Raven: HELP_QUIT, which MFC frames send as they close, finds no help open
	// and succeeds; asking for a help file fails.
	for (const auto *name : {"WinHelpW", "WinHelpA"})
		registry.add(name, 4, [](ApiCall &call) { call.ret(call.u32(2) == 2 ? 1 : 0); });
	registry.add("SubtractRect", 3, [](ApiCall &call) {
		const auto minuend = read_rect(call, call[1]), subtrahend = read_rect(call, call[2]);
		Rect result = minuend;
		const bool empty = minuend.right <= minuend.left || minuend.bottom <= minuend.top;
		const Rect overlap{std::max(minuend.left, subtrahend.left), std::max(minuend.top, subtrahend.top),
			std::min(minuend.right, subtrahend.right), std::min(minuend.bottom, subtrahend.bottom)};
		if (empty) {
			write_rect(call, call[0], {0, 0, 0, 0});
			call.ret(0);
			return;
		}
		// The difference stays a rectangle only when the subtrahend spans the minuend on one axis.
		if (overlap.right > overlap.left && overlap.bottom > overlap.top) {
			if (overlap.left <= minuend.left && overlap.right >= minuend.right) {
				if (overlap.top <= minuend.top)
					result.top = overlap.bottom;
				else if (overlap.bottom >= minuend.bottom)
					result.bottom = overlap.top;
			} else if (overlap.top <= minuend.top && overlap.bottom >= minuend.bottom) {
				if (overlap.left <= minuend.left)
					result.left = overlap.right;
				else if (overlap.right >= minuend.right)
					result.right = overlap.left;
			}
		}
		const bool nothing = result.right <= result.left || result.bottom <= result.top;
		write_rect(call, call[0], nothing ? Rect{0, 0, 0, 0} : result);
		call.ret(!nothing);
	});
	registry.add("GetTopWindow", 1, [this](ApiCall &call) {
		const auto parent = call[0] ? call[0] : desktop_window();
		const auto children = objects.child_windows(call[0] ? parent : 0);
		call.ret(children.empty() ? 0 : children.back());
	});

	// Message filtering never blocks.
	registry.add("ChangeWindowMessageFilterEx", 4, [this](ApiCall &call) {
		if (!std::as_const(objects).window(call[0])) {
			call.fail(1400);
			return;
		}
		call.ret(1);
	});

	// ---- timers owned by the system (carets, control scrolling) ----
	registry.add("SetSystemTimer", 4, [this](ApiCall &call) {
		if (call[0] && !std::as_const(objects).window(call[0])) {
			call.fail(1400);
			return;
		}
		const auto interval = std::clamp<uint32_t>(call.u32(2), 10, 0x7fffffff);
		std::erase_if(timers, [&](const Timer &timer) { return timer.window == call[0] && timer.id == call[1]; });
		if (timers.size() >= 1024) {
			call.fail(8);
			return;
		}
		timers.push_back({call[0], call[1], call[3], interval, std::chrono::steady_clock::now() + std::chrono::milliseconds(interval), true, environment.thread_id()});
		call.ret(call[1]);
	});
	registry.add("KillSystemTimer", 2, [this](ApiCall &call) {
		const auto before = timers.size();
		std::erase_if(timers, [&](const Timer &timer) { return timer.window == call[0] && timer.id == call[1]; });
		call.ret(before != timers.size());
	});

	// GetGUIThreadInfo(thread, GUITHREADINFO): the desktop's one input state, whichever thread is named. The flags tell a blinking caret,
	// an open menu and a popup menu; the windows are the active, focus and capture ones, the owner of an open menu, none sizing and the
	// caret's, with the caret's rectangle in its window's client coordinates. The structure's size must be the one of the program's width.
	registry.add("GetGUIThreadInfo", 2, [this](ApiCall &call) {
		const size_t pointer = call.pointer_width(), size = pointer == 8 ? 72 : 48;
		if (!call[1] || call.load<uint32_t>(call[1]) != size) {
			call.fail(87);
			return;
		}
		const auto live = [&](uint64_t handle) { return handle && std::as_const(objects).window(handle) ? handle : 0; };
		uint32_t flags = 0;
		if (caret && !caret->hidden) flags |= 1;
		if (menu_active()) flags |= 4;
		if (!popups.empty()) flags |= 0x10;
		uint64_t menu_owner = open_menu_window;
		if (!menu_owner && !popups.empty()) menu_owner = popups.front().parent;
		const uint64_t windows[] = {live(active), live(focus), live(capture), live(menu_owner), 0, caret ? live(caret->window) : 0};
		call.store<uint32_t>(call[1] + 4, flags);
		for (size_t index = 0; index < 6; ++index)
			call.store_pointer(call[1] + 8 + index * pointer, windows[index]);
		const uint64_t rect = call[1] + 8 + 6 * pointer;
		const int32_t box[] = {caret ? caret->x : 0, caret ? caret->y : 0, caret ? caret->x + caret->width : 0, caret ? caret->y + caret->height : 0};
		for (size_t index = 0; index < 4; ++index)
			call.store<int32_t>(rect + index * 4, box[index]);
		call.ret(1);
	});
	// ---- caret ----
	registry.add("CreateCaret", 4, [this](ApiCall &call) {
		if (!std::as_const(objects).window(call[0])) {
			call.fail(1400);
			return;
		}
		if (caret && caret->drawn) {
			caret->hidden = 1;
			caret_sync();
		}
		int32_t width = call.i32(2), height = call.i32(3);
		if (width <= 0) width = 1;
		if (height <= 0) height = 16;
		caret = Caret{call[0], width, height, 0, 0, 1, false, false, std::chrono::steady_clock::now() + std::chrono::milliseconds(caret_blink == UINT32_MAX ? 530U : std::max(caret_blink, 50U))};
		if (call[1] > 1)
			if (const auto *shape = objects.bitmap(call[1]); shape && shape->depth == 1 && !shape->shared && !shape->address)
				caret->blank = std::all_of(shape->bits.begin(), shape->bits.end(), [](uint8_t byte) { return byte == 0; });
		tell_text_place();
		call.ret(1);
	});
	registry.add("DestroyCaret", 0, [this](ApiCall &call) {
		if (!caret) {
			call.fail(1413);
			return;
		}
		caret->hidden = 1;
		caret_sync();
		caret.reset();
		call.ret(1);
	});
	registry.add("SetCaretPos", 2, [this](ApiCall &call) {
		if (!caret) {
			call.fail(1413);
			return;
		}
		const bool shown = caret->drawn;
		if (shown) {
			const auto hidden = caret->hidden;
			caret->hidden = 1;
			caret_sync();
			caret->hidden = hidden;
		}
		caret->x = call.i32(0);
		caret->y = call.i32(1);
		caret_sync();
		tell_text_place();
		call.ret(1);
	});
	registry.add("GetCaretPos", 1, [this](ApiCall &call) {
		if (!caret) {
			call.fail(1413);
			return;
		}
		call.store<int32_t>(call[0], caret->x);
		call.store<int32_t>(call[0] + 4, caret->y);
		call.ret(1);
	});
	registry.add("ShowCaret", 1, [this](ApiCall &call) {
		if (!caret || (call[0] && caret->window != call[0])) {
			call.ret(0);
			return;
		}
		caret->hidden = std::max(0, caret->hidden - 1);
		caret_sync();
		call.ret(1);
	});
	registry.add("HideCaret", 1, [this](ApiCall &call) {
		if (!caret || (call[0] && caret->window != call[0])) {
			call.ret(0);
			return;
		}
		++caret->hidden;
		caret_sync();
		call.ret(1);
	});

	// ---- the names of clipboard formats, which compare without case; "#1234" is the format of that number ----
	const auto clipboard_format = [this](const std::u16string &name) -> uint32_t {
		if (name.size() > 1 && name.size() < 7 && name[0] == u'#' && std::all_of(name.begin() + 1, name.end(), [](char16_t digit) { return digit >= u'0' && digit <= u'9'; })) {
			uint32_t number = 0;
			for (const auto digit : name.substr(1))
				number = number * 10 + (digit - u'0');
			if (number && number < 0xc000)
				return number;
		}
		std::u16string folded = name;
		for (auto &character : folded)
			character = fold_case(character);
		auto &known = registered_messages[u"clipboard:" + folded];
		if (!known)
			known = registered_names().add(u"clipboard:" + name, true);
		return known;
	};
	registry.add("RegisterClipboardFormatW", 1, [clipboard_format](ApiCall &call) {
		const auto name = call.wide(call[0], 255);
		// Windows leaves the last error alone for an empty name.
		if (name.empty()) {
			call.ret(0);
			return;
		}
		if (const uint32_t format = clipboard_format(name))
			call.ret(format);
		else
			call.fail(8);
	});
	registry.add("RegisterClipboardFormatA", 1, [clipboard_format](ApiCall &call) {
		const auto name = from_ansi(call.narrow(call[0], 255), system_ansi_page());
		// Windows leaves the last error alone for an empty name.
		if (name.empty()) {
			call.ret(0);
			return;
		}
		if (const uint32_t format = clipboard_format(name))
			call.ret(format);
		else
			call.fail(8);
	});
	// The name of a registered format; the predefined formats have none.
	const auto format_name = [](uint32_t format) -> std::optional<std::u16string> {
		const auto name = format >= 0xc000 && format <= 0xffff ? registered_names().name(uint16_t(format)) : std::nullopt;
		if (!name || !name->starts_with(u"clipboard:"))
			return std::nullopt;
		return name->substr(10);
	};
	registry.add("GetClipboardFormatNameW", 3, [format_name](ApiCall &call) {
		const auto name = format_name(call.u32(0));
		const int32_t capacity = call.i32(2);
		if (!name || capacity <= 0) {
			call.fail(87);
			return;
		}
		const auto text = name->substr(0, size_t(capacity - 1));
		call.put_wide(call[1], text, size_t(capacity));
		call.ret(text.size());
	});
	registry.add("GetClipboardFormatNameA", 3, [format_name](ApiCall &call) {
		const auto name = format_name(call.u32(0));
		const int32_t capacity = call.i32(2);
		if (!name || capacity <= 0) {
			call.fail(87);
			return;
		}
		auto text = to_ansi(*name, system_ansi_page());
		text = text.substr(0, size_t(capacity - 1));
		call.put_narrow(call[1], text, size_t(capacity));
		call.ret(text.size());
	});
	// Text copied by the guest is offered to the host selection when the clipboard closes; text another host client
	// copied replaces the contents the next time the guest looks, with the line ends converted on both sides.
	const auto publish_host = [this](ApiCall &call) {
		if (!presentation.clipboard_publish || clipboard_published == clipboard_sequence)
			return;
		clipboard_published = clipboard_sequence;
		const auto found = clipboard_data.find(13);
		if (found == clipboard_data.end() || !found->second)
			return;
		const auto text = to_utf8(call.wide(global_memory.data ? global_memory.data(found->second) : found->second, 1 << 24));
		std::string host;
		for (size_t at = 0; at < text.size(); ++at)
			if (text[at] != '\r' || at + 1 >= text.size() || text[at + 1] != '\n')
				host.push_back(text[at]);
		presentation.clipboard_publish(host);
	};
	const auto import_host = [this](ApiCall &call) {
		if (!presentation.clipboard_fetch || !global_memory.allocate || clipboard_window)
			return;
		const auto fetched = presentation.clipboard_fetch();
		if (!fetched || fetched->first == host_selection)
			return;
		host_selection = fetched->first;
		std::u16string wide;
		for (const auto character : from_utf8(fetched->second)) {
			if (character == u'\n' && (wide.empty() || wide.back() != u'\r'))
				wide.push_back(u'\r');
			wide.push_back(character);
		}
		const auto unicode = global_memory.allocate((wide.size() + 1) * 2), ansi = global_memory.allocate(wide.size() + 1);
		if (!unicode || !ansi)
			return;
		call.write(unicode, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(wide.c_str()), (wide.size() + 1) * 2));
		std::string narrow;
		for (const auto character : wide)
			narrow.push_back(character < 0x100 ? char(character) : '?');
		call.write(ansi, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(narrow.c_str()), narrow.size() + 1));
		clipboard_data.clear();
		clipboard_data[13] = unicode;
		clipboard_data[1] = ansi;
		clipboard_owner = 0;
		++clipboard_sequence;
		clipboard_published = clipboard_sequence;
		clipboard_changed();
	};
	registry.add("OpenClipboard", 1, [this, import_host](ApiCall &call) {
		if (clipboard_window == UINT64_MAX) {
			call.fail(1418);
			return;
		}
		import_host(call);
		clipboard_window = call[0] ? call[0] : UINT64_MAX - 1;
		clipboard_opened_sequence = clipboard_sequence;
		call.ret(1);
	});
	registry.add("CloseClipboard", 0, [this, publish_host](ApiCall &call) {
		if (!clipboard_window) {
			call.fail(1418);
			return;
		}
		clipboard_window = 0;
		publish_host(call);
		if (clipboard_sequence != clipboard_opened_sequence)
			clipboard_changed();
		call.ret(1);
	});
	registry.add("EmptyClipboard", 0, [this](ApiCall &call) {
		if (!clipboard_window) {
			call.fail(1418);
			return;
		}
		clipboard_data.clear();
		clipboard_owner = clipboard_window == UINT64_MAX - 1 ? 0 : clipboard_window;
		++clipboard_sequence;
		call.ret(1);
	});
	registry.add("SetClipboardData", 2, [this](ApiCall &call) {
		if (!clipboard_window) {
			call.fail(1418);
			return;
		}
		if (call[1])
			clipboard_data[call.u32(0)] = call[1];
		else
			clipboard_data.erase(call.u32(0));
		++clipboard_sequence;
		call.ret(call[1]);
	});
	registry.add("GetClipboardData", 1, [this](ApiCall &call) {
		if (!clipboard_window) {
			call.fail(1418);
			return;
		}
		const auto found = clipboard_data.find(call.u32(0));
		call.ret(found == clipboard_data.end() ? 0 : found->second);
	});
	registry.add("IsClipboardFormatAvailable", 1, [this, import_host](ApiCall &call) { import_host(call); call.ret(clipboard_data.contains(call.u32(0))); });
	registry.add("CountClipboardFormats", 0, [this, import_host](ApiCall &call) { import_host(call); call.ret(clipboard_data.size()); });
	// The first of a list of formats that the clipboard has: 0 when it is empty, -1 when it has none of them.
	registry.add("GetPriorityClipboardFormat", 2, [this, import_host](ApiCall &call) {
		import_host(call);
		if (clipboard_data.empty()) {
			call.ret(0);
			return;
		}
		const int count = int(call.u32(1));
		const auto list = count > 0 && call[0] ? call.read(call[0], size_t(count) * 4) : std::vector<uint8_t>{};
		for (size_t at = 0; at + 4 <= list.size(); at += 4) {
			uint32_t format = 0;
			std::memcpy(&format, list.data() + at, 4);
			if (clipboard_data.contains(format)) {
				call.ret(format);
				return;
			}
		}
		call.ret(uint32_t(-1));
	});
	registry.add("EnumClipboardFormats", 1, [this, import_host](ApiCall &call) {
		import_host(call);
		const auto next = clipboard_data.upper_bound(call.u32(0));
		call.ret(next == clipboard_data.end() ? 0 : next->first);
	});
	registry.add("GetClipboardOwner", 0, [this](ApiCall &call) { call.ret(clipboard_owner); });
	registry.add("GetClipboardSequenceNumber", 0, [this, import_host](ApiCall &call) { import_host(call); call.ret(clipboard_sequence); });
	// A listener gets WM_CLIPBOARDUPDATE once the clipboard closes after a change, and after text another host client copied comes in.
	registry.add("AddClipboardFormatListener", 1, [this](ApiCall &call) {
		if (!objects.window(call[0])) {
			call.fail(1400);
			return;
		}
		clipboard_listeners.insert(call[0]);
		call.ret(1);
	});
	registry.add("RemoveClipboardFormatListener", 1, [this](ApiCall &call) {
		if (!clipboard_listeners.erase(call[0])) {
			call.fail(1400);
			return;
		}
		call.ret(1);
	});
	registry.add("SetClipboardViewer", 1, [](ApiCall &call) { call.ret(0); });
	registry.add("ChangeClipboardChain", 2, [](ApiCall &call) { call.ret(1); });

	// ---- keyboard state and layout ----
	// The left and right modifier keys share the state of their generic key.
	// The left and right SHIFT, CONTROL and MENU keys keep their own state beside the shared one.
	registry.add("GetKeyState", 1, [this](ApiCall &call) {
		const auto vk = call.u32(0) & 0xff;
		call.ret(uint16_t(((vk_state[vk] & 0x80) ? 0xff80 : 0) | (vk_state[vk] & 1)));
	});
	registry.add("GetAsyncKeyState", 1, [this](ApiCall &call) {
		const auto vk = call.u32(0) & 0xff;
		call.ret((vk_async[vk] & 0x80) ? 0x8000 : 0);
	});
	registry.add("GetKeyboardState", 1, [this](ApiCall &call) {
		call.write(call[0], std::span<const uint8_t>(vk_state.data(), vk_state.size()));
		call.ret(1);
	});
	registry.add("SetKeyboardState", 1, [this](ApiCall &call) {
		const auto bytes = call.read(call[0], vk_state.size());
		std::copy(bytes.begin(), bytes.end(), vk_state.begin());
		call.ret(1);
	});
	for (const bool extended : {false, true}) {
		registry.add(extended ? "GetClassInfoExA" : "GetClassInfoA", 3, [this, extended](ApiCall &call) {
			const uint64_t name = call[1];
			const uint64_t args[] = {call[0], name, call[2]};
			try {
				const uint16_t id = name && name <= UINT16_MAX ? atom(name, call[0]) : objects.find_class(call[0], call.narrow(name));
				call.ret(fill_class_info(id, extended, args));
			} catch (uint32_t error) {
				call.fail(error);
			}
		});
	}
	const auto map_key = [](ApiCall &call) {
		const uint32_t code = call.u32(0), type = call.u32(1);
		if (type == 0 || type == 4) {
			for (uint32_t scan = 1; scan < 89; ++scan)
				if (scan_to_vk[scan] == code || (code == 0xa0 && scan == 42) || (code == 0xa1 && scan == 54) || (code == 0xa2 && scan == 29) || (code == 0xa4 && scan == 56)) {
					call.ret(scan);
					return;
				}
			call.ret(0);
		} else if (type == 1 || type == 3) {
			call.ret(code < 89 ? scan_to_vk[code] : 0);
		} else if (type == 2) {
			call.ret(key_characters(code).second ? std::toupper(key_characters(code).first) : 0);
		} else {
			call.ret(0);
		}
	};
	// There is one keyboard layout, whichever layout the Ex forms name.
	registry.add("MapVirtualKeyW", 2, map_key);
	registry.add("MapVirtualKeyExW", 3, map_key);
	const auto map_key_ansi = [](ApiCall &call) {
		const uint32_t code = call.u32(0), type = call.u32(1);
		if (type == 1 || type == 3)
			call.ret(code < 89 ? scan_to_vk[code] : 0);
		else if (type == 0) {
			for (uint32_t scan = 1; scan < 89; ++scan)
				if (scan_to_vk[scan] == code) {
					call.ret(scan);
					return;
				}
			call.ret(0);
		} else {
			call.ret(key_characters(code).first ? std::toupper(key_characters(code).first) : 0);
		}
	};
	registry.add("MapVirtualKeyA", 2, map_key_ansi);
	registry.add("MapVirtualKeyExA", 3, map_key_ansi);
	// There is one keyboard layout, whichever layout VkKeyScanEx names.
	const auto key_scan = [](ApiCall &call) {
		const char16_t c = char16_t(call.u32(0));
		for (uint32_t vk = 8; vk < 0xe0; ++vk) {
			const auto pair = key_characters(vk);
			if (pair.first == c) {
				call.ret(vk);
				return;
			}
			if (pair.second == c && pair.second != pair.first) {
				call.ret(vk | 0x100);
				return;
			}
		}
		call.ret(0xffff);
	};
	registry.add("VkKeyScanW", 1, key_scan);
	registry.add("VkKeyScanExW", 2, key_scan);
	const auto key_scan_ansi = [key_scan](ApiCall &call) {
		const char narrow = char(call.u32(0));
		const auto wide = from_ansi(std::string(1, narrow), system_ansi_page());
		auto inner = call.with({wide.empty() ? 0U : uint32_t(wide[0]), 0});
		key_scan(inner);
		call.ret(inner.result);
	};
	registry.add("VkKeyScanA", 1, key_scan_ansi);
	registry.add("VkKeyScanExA", 2, key_scan_ansi);
	registry.add("GetKeyNameTextW", 3, [](ApiCall &call) {
		const uint32_t scan = (call.u32(0) >> 16) & 0xff;
		const bool extended = call.u32(0) & (1U << 24);
		uint32_t vk = scan < 89 ? scan_to_vk[scan] : 0;
		if (extended) {
			if (scan == 0x47) vk = 0x24; else if (scan == 0x4f) vk = 0x23; else if (scan == 0x48) vk = 0x26; else if (scan == 0x50) vk = 0x28;
			else if (scan == 0x4b) vk = 0x25; else if (scan == 0x4d) vk = 0x27; else if (scan == 0x52) vk = 0x2d; else if (scan == 0x53) vk = 0x2e;
			else if (scan == 0x49) vk = 0x21; else if (scan == 0x51) vk = 0x22;
		}
		const auto name = key_name(vk);
		if (name.empty() || call.i32(2) <= 0) {
			call.ret(0);
			return;
		}
		const size_t capacity = size_t(call.i32(2));
		call.put_wide(call[1], name.substr(0, capacity - 1), capacity);
		call.ret(std::min(name.size(), capacity - 1));
	});
	const auto to_unicode = [](ApiCall &call, bool wide) {
		const uint32_t vk = call.u32(0);
		const auto state = call.read(call[2], 256);
		const bool shift = state[0x10] & 0x80, control = state[0x11] & 0x80, caps = state[0x14] & 1;
		auto pair = key_characters(vk);
		char16_t result = shift ? pair.second : pair.first;
		if (vk >= 'A' && vk <= 'Z' && caps)
			result = shift ? pair.first : pair.second;
		if (control && vk >= 'A' && vk <= 'Z')
			result = char16_t(vk - 'A' + 1);
		if (!result) {
			call.ret(0);
			return;
		}
		if (wide)
			call.store<uint16_t>(call[3], result);
		else
			call.store<uint16_t>(call[3], uint16_t(result & 0xff));
		call.ret(1);
	};
	registry.add("ToAscii", 5, [=](ApiCall &call) { to_unicode(call, false); });
	registry.add("ToUnicode", 6, [=](ApiCall &call) {
		// ToUnicode takes a wide buffer and a count; reuse the translation with a two-byte store.
		to_unicode(call, true);
	});
	// The Ex forms add the keyboard layout to translate with; the only layout here is the one the plain forms use.
	registry.add("ToUnicodeEx", 7, [=](ApiCall &call) { to_unicode(call, true); });
	registry.add("ToAsciiEx", 6, [=](ApiCall &call) { to_unicode(call, false); });

	// ---- tracking and hooks ----
	registry.add("TrackMouseEvent", 1, [this](ApiCall &call) {
		const uint32_t flags = call.load<uint32_t>(call[0] + 4);
		const uint64_t window = call.load<uint64_t>(call[0] + 8);
		if (flags & 0x80000000U) {
			if (tracking.window == window)
				tracking = {};
			call.ret(1);
			return;
		}
		if (!std::as_const(objects).window(window)) {
			call.fail(1400);
			return;
		}
		tracking = {window, flags};
		call.ret(1);
	});
	registry.add("_TrackMouseEvent", 1, [this](ApiCall &call) {
		const uint32_t flags = call.load<uint32_t>(call[0] + 4);
		const uint64_t window = call.load<uint64_t>(call[0] + 8);
		if (std::as_const(objects).window(window) && !(flags & 0x80000000U))
			tracking = {window, flags};
		call.ret(1);
	});
	registry.add("SetWindowsHookExW", 4, [this](ApiCall &call) {
		const int32_t id = call.i32(0);
		if (id < -1 || id > 14 || !call[1]) {
			call.fail(87);
			return;
		}
		Hook hook{++next_hook, id, call[1], call.u32(3)};
		hooks.insert(hooks.begin(), hook);
		publish_hooks();
		sent_hooks_changed(id);
		call.ret(hook.handle);
	});
	registry.add("SetWindowsHookExA", 4, [this](ApiCall &call) {
		const int32_t id = call.i32(0);
		if (id < -1 || id > 14 || !call[1]) {
			call.fail(87);
			return;
		}
		Hook hook{++next_hook, id, call[1], call.u32(3)};
		hooks.insert(hooks.begin(), hook);
		publish_hooks();
		sent_hooks_changed(id);
		call.ret(hook.handle);
	});
	// AnimateWindow shows or hides at once: the slide, roll and blend effects only change how the transition looks. Showing a visible
	// window or hiding a hidden one fails, as it does on Windows.
	registry.add("AnimateWindow", 3, [this](ApiCall &call) {
		const uint32_t flags = call.u32(2);
		if (!std::as_const(objects).window(call[0])) {
			call.fail(1400);
			return;
		}
		const bool hide = flags & 0x10000, visible = objects.window_visible(call[0]);
		if (hide != visible) {
			call.ret(0);
			return;
		}
		try {
			show_window(call[0], hide ? 0 : (flags & 0x20000) ? 5 : 8);
		} catch (uint32_t error) {
			call.fail(error);
			return;
		}
		call.ret(1);
	});
	registry.add("UnhookWindowsHookEx", 1, [this](ApiCall &call) {
		const auto found = std::find_if(hooks.begin(), hooks.end(), [&](const Hook &hook) { return hook.handle == call[0]; });
		if (found == hooks.end()) {
			call.fail(1404);
			return;
		}
		const auto id = found->id;
		hooks.erase(found);
		publish_hooks();
		sent_hooks_changed(id);
		call.ret(1);
	});
	registry.add("CallNextHookEx", 4, [this](ApiCall &call) {
		// The hook the thread is in counts, not the one the program names, which may be none.
		const auto running = running_hooks.find(environment.thread_id());
		const auto current = running != running_hooks.end() ? running->second : call[0];
		const auto found = std::find_if(hooks.begin(), hooks.end(), [&](const Hook &hook) { return hook.handle == current; });
		if (found == hooks.end()) {
			call.ret(0);
			return;
		}
		call.ret(call_hooks(found->id, call.i32(1), call[2], call[3], current));
	});
	registry.add("CallMsgFilterW", 2, [this](ApiCall &call) {
		call.ret(call_hooks(-1, call.i32(1), 0, call[0]));
	});

	// ---- window regions and the system menu ----
	registry.add("SetWindowRgn", 3, [this](ApiCall &call) {
		if (!std::as_const(objects).window(call[0])) {
			call.fail(1400);
			return;
		}
		call.ret(1);
	});
	registry.add("GetWindowRgn", 2, [this](ApiCall &call) {
		if (!std::as_const(objects).window(call[0])) {
			call.fail(1400);
			return;
		}
		call.ret(0);
	});
	// No window keeps a region, so there is no box to report: ERROR, as for a window that never had one.
	registry.add("GetWindowRgnBox", 2, [this](ApiCall &call) {
		if (!std::as_const(objects).window(call[0])) {
			call.fail(1400);
			return;
		}
		call.ret(0);
	});
	registry.add("GetSystemMenu", 2, [this](ApiCall &call) {
		const auto *window = std::as_const(objects).window(call[0]);
		if (!window) {
			call.fail(1400);
			return;
		}
		if (call.u32(1)) {
			call.ret(0);
			return;
		}
		const auto handle = system_menu(call[0]);
		if (!handle) {
			call.fail(8);
			return;
		}
		call.ret(handle);
	});

	// ---- scrolling the client area ----
	// ScrollDC(dc, dx, dy, scroll rectangle, clip rectangle, update region, update rectangle): the bits of the scroll rectangle (the
	// whole surface without one) move by dx, dy, landing only inside the clip rectangle; nothing is invalidated. What the move
	// uncovered inside the clip rectangle is the update region and, as its bounds, the update rectangle.
	registry.add("ScrollDC", 7, [this](ApiCall &call) {
		auto *dc = objects.dc(call[0]);
		if (!dc) {
			call.fail(6);
			return;
		}
		const int32_t dx = call.i32(1), dy = call.i32(2);
		Rect area{0, 0, 0, 0};
		if (call[3]) {
			area = read_rect(call, call[3]);
		} else if (const auto *window = std::as_const(objects).window(dc->window)) {
			area = {0, 0, window->width, window->height};
		} else if (const auto *bitmap = objects.bitmap(dc->bitmap)) {
			area = {0, 0, int32_t(bitmap->width), int32_t(bitmap->height)};
		}
		Rect clip = area;
		if (call[4]) {
			const auto given = read_rect(call, call[4]);
			clip = {std::max(area.left, given.left), std::max(area.top, given.top), std::min(area.right, given.right), std::min(area.bottom, given.bottom)};
		}
		DesktopRegion uncovered;
		if (clip.right > clip.left && clip.bottom > clip.top) {
			uncovered.add({clip.left, clip.top, clip.right, clip.bottom});
			const Rect target{std::max(clip.left, area.left + dx), std::max(clip.top, area.top + dy),
				std::min(clip.right, area.right + dx), std::min(clip.bottom, area.bottom + dy)};
			if (target.right > target.left && target.bottom > target.top) {
				if (dx || dy)
					blit(objects, *dc, target.left, target.top, target.right - target.left, target.bottom - target.top, dc,
						target.left - dx, target.top - dy, target.right - target.left, target.bottom - target.top, 0x00cc0020);
				uncovered.subtract({target.left, target.top, target.right, target.bottom});
			}
			if (dc->window && (dx || dy))
				drawing(dc->window);
		}
		if (call[5] && !objects.replace_region(call[5], uncovered)) {
			call.fail(6);
			return;
		}
		if (call[6]) {
			const auto box = uncovered.empty() ? DesktopRect{0, 0, 0, 0} : uncovered.bounds();
			write_rect(call, call[6], {box.left, box.top, box.right, box.bottom});
		}
		call.ret(1);
	});
	registry.add("ScrollWindowEx", 8, [this](ApiCall &call) {
		auto *window = objects.window(call[0]);
		if (!window) {
			call.fail(1400);
			return;
		}
		const int32_t dx = call.i32(1), dy = call.i32(2);
		Rect area{0, 0, window->width, window->height};
		if (call[3])
			area = read_rect(call, call[3]);
		Rect clip = area;
		if (call[4]) {
			const auto given = read_rect(call, call[4]);
			clip = {std::max(area.left, given.left), std::max(area.top, given.top), std::min(area.right, given.right), std::min(area.bottom, given.bottom)};
		}
		const uint32_t flags = call.u32(7);
		const auto dc_handle = surface_dc(call[0]);
		auto *dc = objects.dc(dc_handle);
		if (dc && clip.right > clip.left && clip.bottom > clip.top && (dx || dy)) {
			// The destination is the scrolled rectangle limited to the clip rectangle.
			const Rect target{std::max(clip.left, area.left + dx), std::max(clip.top, area.top + dy),
				std::min(clip.right, area.right + dx), std::min(clip.bottom, area.bottom + dy)};
			if (target.right > target.left && target.bottom > target.top)
				blit(objects, *dc, target.left, target.top, target.right - target.left, target.bottom - target.top, dc,
					target.left - dx, target.top - dy, target.right - target.left, target.bottom - target.top, 0x00cc0020);
			// What the scroll did not cover must be redrawn.
			const Rect covered = target;
			auto invalidate = [&](Rect part) {
				if (part.right > part.left && part.bottom > part.top && (flags & 2))
					objects.invalidate(call[0], {part.left, part.top, part.right, part.bottom}, (flags & 4) != 0);
			};
			invalidate({clip.left, clip.top, clip.right, covered.top});
			invalidate({clip.left, covered.bottom, clip.right, clip.bottom});
			invalidate({clip.left, covered.top, covered.left, covered.bottom});
			invalidate({covered.right, covered.top, clip.right, covered.bottom});
			if (flags & 1)
				for (const auto child : objects.child_windows(call[0]))
					shift_window(child, dx, dy);
			drawing(call[0]);
		}
		if (call[6])
			write_rect(call, call[6], {0, 0, 0, 0});
		call.ret(1);
	});
	// ValidateRgn(window, region): the region, in client coordinates, no longer needs painting; without one the whole client area.
	registry.add("ValidateRgn", 2, [this](ApiCall &call) {
		const auto *window = std::as_const(objects).window(call[0]);
		if (!window) {
			call.fail(1400);
			return;
		}
		bool done;
		if (!call[1]) {
			done = objects.validate(call[0], DesktopRect{0, 0, window->width, window->height});
		} else if (const auto *region = objects.region(call[1])) {
			done = objects.validate(call[0], *region);
		} else {
			call.fail(6);
			return;
		}
		if (!done) {
			call.fail(8);
			return;
		}
		call.ret(1);
	});
	registry.add("InvalidateRgn", 3, [this](ApiCall &call) {
		if (!std::as_const(objects).window(call[0])) {
			call.fail(1400);
			return;
		}
		if (!call[1]) {
			const auto *window = std::as_const(objects).window(call[0]);
			objects.invalidate(call[0], {0, 0, window->width, window->height}, call.u32(2) != 0);
		} else if (const auto *region = objects.region(call[1])) {
			const auto bounds = region->bounds();
			objects.invalidate(call[0], bounds, call.u32(2) != 0);
		} else {
			call.fail(6);
			return;
		}
		call.ret(1);
	});
	registry.add("GetDCEx", 3, [this](ApiCall &call) {
		const auto target = call[0] ? call[0] : desktop_window();
		if (!std::as_const(objects).window(target)) {
			// A window of another process: a context over the pixels shared with it.
			try {
				call.ret(foreign_dc(target));
			} catch (uint32_t error) {
				call.fail(error);
			}
			return;
		}
		// Device contexts are always window-relative and clipped to the window; region flags narrow them further.
		const uint32_t flags = call.u32(2);
		const bool whole = flags & 1;
		const auto base = surface_dc(target);
		auto *dc = objects.dc(base);
		if (!dc) {
			call.fail(1400);
			return;
		}
		DesktopDC device{dc->bitmap, dc->default_bitmap, target};
		device.leased = true;
		device.font = dc->font;
		objects.configure_window_dc(target, device, whole);
		if (call[1] && (flags & 0x60)) {
			if (const auto *region = objects.region(call[1])) {
				DesktopRegion copy = *region;
				device.application_clip = std::move(copy);
			}
		}
		const auto handle = objects.add(device);
		if (!handle) {
			call.fail(8);
			return;
		}
		call.ret(handle);
	});

	// ---- ANSI entry points over the Unicode implementation ----
	const auto call_wide = [this](ApiCall &call, uint64_t window, uint32_t message, uint64_t wparam, uint64_t lparam) -> uint64_t {
		return send(window, message, wparam, lparam);
	};
	const auto narrow_to_scratch = [this](const std::string &text) {
		const auto wide = from_ansi(text, system_ansi_page());
		std::vector<uint8_t> bytes((wide.size() + 1) * 2, 0);
		std::memcpy(bytes.data(), wide.data(), wide.size() * 2);
		const auto at = scratch_allocate(bytes.size());
		process.write_memory(at, bytes);
		return at;
	};
	// Messages that carry text need their strings converted in both directions.
	const auto send_ansi = [=, this](ApiCall &call, uint64_t window, uint32_t message, uint64_t wparam, uint64_t lparam) -> uint64_t {
		const bool text_in = message == 0x0c || message == 0xc2 || message == 0x143 || message == 0x14a || message == 0x14c || message == 0x14d ||
			message == 0x180 || message == 0x181 || message == 0x18f || message == 0x18c;
		const bool text_out = message == 0x0d || message == 0x148 || message == 0x189;
		if (text_in && lparam)
			return call_wide(call, window, message, wparam, narrow_to_scratch(call.narrow(lparam, 65536)));
		if (text_out && lparam) {
			size_t capacity = message == 0x0d ? size_t(wparam) : 4096;
			if (capacity == 0)
				return 0;
			const auto buffer = scratch_allocate(capacity * 2 + 16);
			const auto result = call_wide(call, window, message, wparam, buffer);
			if (result == UINT64_MAX || (message == 0x0d && !capacity))
				return result;
			const auto text = call.wide(buffer, capacity);
			call.put_narrow(lparam, to_ansi(text, system_ansi_page()), capacity);
			return std::min<size_t>(text.size(), capacity - 1);
		}
		// WM_MDICREATE: the class, unless it is an atom, and the title of a MDICREATESTRUCT.
		if (message == 0x220 && lparam) {
			const size_t width = call.pointer_width(), size = width == 4 ? 36 : 56;
			const auto request = scratch_allocate(size);
			process.write_memory(request, call.read(lparam, size));
			for (const size_t place : {size_t(0), width})
				if (const auto text = call.load_pointer(lparam + place); text > 0xffff)
					call.store_pointer(request + place, narrow_to_scratch(call.narrow(text, 65536)));
			return call_wide(call, window, message, wparam, request);
		}
		if ((message == 0x102 || message == 0x106 || message == 0x103) && wparam < 0x100)
			wparam = from_ansi(std::string(1, char(wparam)), system_ansi_page())[0];
		return call_wide(call, window, message, wparam, lparam);
	};
	registry.add("SendMessageA", 4, [=](ApiCall &call) { call.ret(send_ansi(call, call[0], call.u32(1), call[2], call[3])); });
	// The waiting and notifying forms: SendMessageTimeout(window, message, first, second, flags, time, answer), as the wide one does it.
	registry.add("SendMessageTimeoutA", 7, [=, this](ApiCall &call) {
		std::optional<uint64_t> answer = 0;
		if (to_every_window(call[0]))
			answer = send_to_all(call.u32(1), call[2], call[3], std::chrono::milliseconds(call.u32(5)));
		else {
			if (std::as_const(objects).window(call[0]))
				answer = send_ansi(call, call[0], call.u32(1), call[2], call[3]);
			else if (foreign_window_size(call[0]))
				answer = send_foreign(call[0], call.u32(1), call[2], call[3], std::chrono::milliseconds(call.u32(5)));
			else {
				call.fail(1400);
				return;
			}
		}
		if (!answer) {
			call.fail(1460);
			return;
		}
		if (call[6])
			call.store_pointer(call[6], *answer);
		call.ret(1);
	});
	// A window of the calling thread takes a notification at once, so text in it is still there; another thread's gets it in its queue.
	registry.add("SendNotifyMessageA", 4, [=, this](ApiCall &call) {
		const auto *window = std::as_const(objects).window(call[0]);
		try {
			if (window && (!window->thread || window->thread == environment.thread_id()))
				send_ansi(call, call[0], call.u32(1), call[2], call[3]);
			else if (window)
				notify(call[0], call.u32(1), call[2], call[3]);
			else
				post(call[0], call.u32(1), call[2], call[3]);
			call.ret(1);
		} catch (const uint32_t &error) {
			call.fail(error);
		}
	});
	registry.add("PostMessageA", 4, [=, this](ApiCall &call) {
		auto wparam = call[2];
		if ((call.u32(1) == 0x102 || call.u32(1) == 0x106) && wparam < 0x100)
			wparam = from_ansi(std::string(1, char(wparam)), system_ansi_page())[0];
		try {
			post(call[0], call.u32(1), wparam, call[3]);
			call.ret(1);
		} catch (const uint32_t &error) {
			call.fail(error);
		}
	});
	registry.add("SetWindowTextA", 2, [=, this](ApiCall &call) {
		send_ansi(call, call[0], 0x0c, 0, call[1]);
		call.ret(1);
	});
	registry.add("GetWindowTextA", 3, [=, this](ApiCall &call) {
		if (call.i32(2) <= 0) {
			call.ret(0);
			return;
		}
		if (const auto foreign = std::as_const(objects).window(call[0]) ? std::nullopt : foreign_window_traits(call[0])) {
			const auto text = to_ansi(from_utf8(foreign->title), system_ansi_page());
			call.put_narrow(call[1], text, size_t(call.i32(2)));
			call.ret(std::min<size_t>(text.size(), size_t(call.i32(2)) - 1));
			return;
		}
		call.ret(send_ansi(call, call[0], 0x0d, call[2], call[1]));
	});
	registry.add("TrackPopupMenu", 7, [=, this](ApiCall &call) {
		try {
			call.ret(track_popup_menu(call[0], call.u32(1), call.i32(2), call.i32(3), call[5]));
		} catch (const uint32_t &error) {
			call.fail(error);
		}
	});
	registry.add("TrackPopupMenuEx", 6, [=, this](ApiCall &call) {
		try {
			call.ret(track_popup_menu(call[0], call.u32(1), call.i32(2), call.i32(3), call[4]));
		} catch (const uint32_t &error) {
			call.fail(error);
		}
	});
	// EndMenu closes the menu that shows, a shortcut menu's loop as well, which then ends with no command chosen.
	registry.add("EndMenu", 0, [=, this](ApiCall &call) {
		if (menu_active())
			menu_close();
		call.ret(1);
	});
	registry.add("GetWindowTextLengthA", 1, [=, this](ApiCall &call) { call.ret(send(call[0], 0x0e, 0, 0)); });
	registry.add("GetDlgItemTextA", 4, [=, this](ApiCall &call) {
		const auto child = [&]() -> uint64_t {
			for (const auto candidate : objects.child_windows(call[0]))
				if (uint32_t(objects.window(candidate)->child_id) == call.u32(1))
					return candidate;
			return 0;
		}();
		if (!child || call.i32(3) <= 0) {
			if (call.i32(3) > 0)
				call.store<uint8_t>(call[2], 0);
			call.ret(0);
			return;
		}
		call.ret(send_ansi(call, child, 0x0d, call[3], call[2]));
	});
	registry.add("SetDlgItemTextA", 3, [=, this](ApiCall &call) {
		for (const auto candidate : objects.child_windows(call[0]))
			if (uint32_t(objects.window(candidate)->child_id) == call.u32(1)) {
				send_ansi(call, candidate, 0x0c, 0, call[2]);
				call.ret(1);
				return;
			}
		call.ret(0);
	});
	registry.add("CallWindowProcA", 5, [this](ApiCall &call) {
		const uint64_t arguments[] = {call[1], call[2], call[3], call[4]};
		const auto result = invoke(call[0], arguments);
		if (result.stop != NativeStop::returned)
			throw result;
		call.ret(result.value);
	});
	registry.add("DefWindowProcA", 4, [=, this](ApiCall &call) {
		const uint64_t arguments[] = {call[0], call[1], call[2], call[3]};
		call.ret(default_message(arguments));
	});
	// Wide characters are single units here (surrogate pairs are two characters to these functions, as on Windows).
	registry.add("CharNextW", 1, [](ApiCall &call) {
		const auto c = call.load<uint16_t>(call[0]);
		call.ret(c ? call[0] + 2 : call[0]);
	});
	registry.add("CharPrevW", 2, [](ApiCall &call) { call.ret(call[1] > call[0] ? call[1] - 2 : call[0]); });
	registry.add("CharPrevA", 2, [](ApiCall &call) { call.ret(call[1] > call[0] ? call[1] - 1 : call[0]); });
	registry.add("CharNextA", 1, [](ApiCall &call) {
		const auto c = call.load<uint8_t>(call[0]);
		call.ret(c ? call[0] + 1 : call[0]);
	});
	// System-wide hot keys belong to the desktop, which delivers none to a guest: each registration is accepted and no WM_HOTKEY arrives.
	registry.add("RegisterHotKey", 4, [](ApiCall &call) { call.ret(1); });
	registry.add("UnregisterHotKey", 2, [](ApiCall &call) { call.ret(1); });
	registry.add("SystemParametersInfoA", 4, [](ApiCall &call) { call.ret(1); });
	// The metrics that carry fonts, laid out for a DPI: NONCLIENTMETRICSW (sizes, then the caption, small caption, menu, status and
	// message fonts), the icon title LOGFONTW and ICONMETRICSW (size, horizontal and vertical spacing, wrap flag, font). False for any
	// other action.
	const auto font_metrics = [](ApiCall &call, uint32_t action, uint32_t parameter, uint64_t pointer, uint32_t dpi) {
		const auto scale = [dpi](int32_t value) { return int32_t((int64_t(value) * dpi + 48) / 96); };
		switch (action) {
		case 0x29: {
			const uint32_t size = parameter ? parameter : call.load<uint32_t>(pointer);
			std::vector<uint8_t> bytes(std::max<size_t>(size, 504), 0);
			const auto put32 = [&](size_t at, int32_t value) { std::memcpy(bytes.data() + at, &value, 4); };
			put32(0, int32_t(size));
			put32(4, scale(1));
			put32(8, scale(17)); put32(12, scale(17));
			put32(16, scale(18)); put32(20, scale(19));
			write_logfont(bytes, 24, scale(-12), 400);
			put32(116, scale(17)); put32(120, scale(19));
			write_logfont(bytes, 124, scale(-12), 400);
			put32(216, scale(18)); put32(220, scale(19));
			write_logfont(bytes, 224, scale(-12), 400);
			write_logfont(bytes, 316, scale(-12), 400);
			write_logfont(bytes, 408, scale(-12), 400);
			if (size > 500)
				put32(500, scale(4));
			call.write(pointer, std::span<const uint8_t>(bytes.data(), std::min<size_t>(size, bytes.size())));
			return true;
		}
		case 0x1f: {
			std::vector<uint8_t> bytes(92, 0);
			write_logfont(bytes, 0, scale(-12), 400);
			call.write(pointer, bytes);
			return true;
		}
		case 0x2d: {
			std::vector<uint8_t> bytes(108, 0);
			const int32_t values[] = {108, scale(75), scale(75), 1};
			std::memcpy(bytes.data(), values, 16);
			write_logfont(bytes, 16, scale(-12), 400);
			call.write(pointer, bytes);
			return true;
		}
		default:
			return false;
		}
	};
	// SystemParametersInfoForDpi(action, parameter, data, update, dpi) answers only the font metrics, scaled for the DPI it names.
	registry.add("SystemParametersInfoForDpi", 5, [font_metrics](ApiCall &call) {
		if (!call[2] || !call.u32(4) || !font_metrics(call, call.u32(0), call.u32(1), call[2], call.u32(4))) {
			call.fail(87);
			return;
		}
		call.ret(1);
	});
	registry.add("SystemParametersInfoW", 4, [this, font_metrics](ApiCall &call) {
		const uint32_t action = call.u32(0), parameter = call.u32(1);
		const uint64_t pointer = call[2];
		const auto &screen = objects.nonclient_metrics();
		if (font_metrics(call, action, parameter, pointer, 96)) {
			call.ret(1);
			return;
		}
		switch (action) {
		case 0x30: {
			const auto work = screen.work_area();
			const int32_t rect[] = {work.left, work.top, work.right, work.bottom};
			call.write(pointer, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(rect), 16));
			call.ret(1);
			return;
		}
		default:
			break;
		}
		// Scalar and boolean queries: the answers describe the single classic desktop.
		const auto answer = [&](uint32_t value) {
			if (pointer)
				call.store<uint32_t>(pointer, value);
			call.ret(1);
		};
		switch (action) {
		case 0x68: answer(3); return;
		case 0x6c: answer(1); return;
		case 0x6a: answer(400); return;
		case 0x26: case 0x4a: case 0x1008: case 0x100a: case 0x1012: case 0x1024: answer(1); return;
		case 0x200e: case 0x2010: answer(1); return;
		case 0x1022: case 0x1026: case 0x1042: answer(0); return;
		case 0x0a: case 0x0d: answer(500); return;
		case 0x20: double_click_time = parameter ? std::min(parameter, 5000U) : 500; call.ret(1); return;
		case 0x0b: answer(0); return;
		// SPI_GETHIGHCONTRAST and SPI_GETANIMATION fill structures whose first field is their size: no high contrast, no minimize animation.
		case 0x42:
			if (pointer) {
				// HIGHCONTRASTW ends in a pointer, four bytes in a 32-bit program, to a scheme name that Windows always supplies.
				if (!high_contrast_scheme)
					high_contrast_scheme = process.map_memory(4096, PROT_READ | PROT_WRITE);
				call.store<uint32_t>(pointer + 4, 0);
				call.store_pointer(pointer + 8, high_contrast_scheme);
			}
			call.ret(1);
			return;
		case 0x48:
			if (pointer)
				call.store<uint32_t>(pointer + 4, 0);
			call.ret(1);
			return;
		// No screen reader, no menu animation, the drop shadow family off.
		case 0x46: case 0x1002: case 0x103e: answer(0); return;
		case 0x66: answer(400); return;
		case 0x2006: answer(1); return;
		case 0x200a: answer(2); return;
		case 0x200c: answer(1400); return;
		default:
			call.ret(1);
		}
	});
}

}
