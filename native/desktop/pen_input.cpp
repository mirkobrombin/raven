#include "windows.h"

#include <algorithm>
#include <chrono>
#include <cmath>

// A pen's input. A window hears a pen as WM_POINTER messages with the position, pressure and tilt behind them (pointer_api.cpp reads those);
// a program that leaves one to the default procedure gets the mouse message it stands for instead.

namespace raven {

namespace {

constexpr uint32_t pointer_update = 0x245, pointer_down = 0x246, pointer_up = 0x247, pointer_enter = 0x249, pointer_leave = 0x24a,
	pointer_activate = 0x24b;
// The messages of the window's frame lie this far below those of its client area.
constexpr uint32_t frame_messages = 4;
constexpr uint32_t flag_new = 1, flag_in_range = 2, flag_in_contact = 4, flag_first_button = 0x10, flag_second_button = 0x20, flag_primary = 0x2000,
	flag_confidence = 0x4000, flag_down = 0x10000, flag_update = 0x20000, flag_up = 0x40000;
constexpr uint32_t left_button = 0x110, right_button = 0x111;
// What GetMessageExtraInfo tells of a mouse message that a pen made.
constexpr uint64_t made_by_a_pen = 0xff515700;
constexpr size_t longest_history = 512, longest_queue = 10000;

bool pen_message(uint32_t message)
{
	return (message >= pointer_update && message <= pointer_up) ||
		(message >= pointer_update - frame_messages && message <= pointer_up - frame_messages);
}

uint64_t place(int64_t x, int64_t y)
{
	return uint16_t(x) | uint64_t(uint16_t(y)) << 16;
}

}

// The mouse button the tip stands for: the right one while the button on the pen's side is held as it comes down.
static uint32_t tip_button(const PenState &state)
{
	return state.buttons & 1 ? right_button : left_button;
}

void NativeWindows::note_pen(const PenState &state)
{
	if (state.contact == (arrival_pen_button != 0))
		return;
	if (state.contact)
		arrival_pen_button = tip_button(state) == right_button ? 2 : 1;
	auto &key = vk_async[arrival_pen_button];
	key = state.contact ? key | 0x80 : key & 0x7f;
	if (!state.contact)
		arrival_pen_button = 0;
}

// A menu that is open and the windows of other processes take a pen as a mouse; true when one of them took it.
bool NativeWindows::pen_as_mouse(const DesktopEvent &event, bool tip_moved)
{
	const auto offer = [this](const DesktopEvent &mouse) { return menu_event(mouse) || guest_event(mouse); };
	if (!event.pen->in_range)
		return offer({0, 0, 0, 0, DesktopEventKind::pointer_leave});
	const bool moved = offer({event.window, 0, 0, 0, DesktopEventKind::pointer_motion, event.x, event.y});
	if (!tip_moved)
		return moved;
	return offer({event.window, pen.button, event.pen->contact, 0, DesktopEventKind::pointer_button, event.x, event.y}) || moved;
}

std::shared_ptr<NativeWindows::PenTrail> NativeWindows::pen_sample(uint32_t flags, uint32_t change)
{
	PenSample sample{pen.state};
	const bool contact = pen.state.contact;
	sample.id = pen.id;
	sample.frame = pen.frame;
	sample.flags = flags | flag_primary | flag_confidence | (pen.state.in_range ? flag_in_range : 0) | (contact ? flag_in_contact : 0);
	if (contact)
		sample.flags |= pen.button == right_button ? flag_second_button : flag_first_button;
	sample.change = change;
	sample.time = message_time();
	sample.counter = uint64_t(std::chrono::steady_clock::now().time_since_epoch().count()) / 100;
	sample.keys = (vk_delivered[0x10] & 0x80 ? 4 : 0) | (vk_delivered[0x11] & 0x80 ? 8 : 0);
	sample.button = pen.button;
	sample.x = pen.x;
	sample.y = pen.y;
	sample.target = pen.over;
	return std::make_shared<PenTrail>(1, sample);
}

// Queues one message of the pen for the window it is over. An update the program has not retrieved yet takes the newer one in: the message
// tells the last place, and the history all of them.
void NativeWindows::queue_pen(uint32_t message, uint32_t flags, uint32_t change)
{
	if (!pen.over || !own_window(pen.over) || messages.size() >= longest_queue)
		return;
	const bool framed = pen.hit != 1 && message >= pointer_update && message <= pointer_up;
	if (framed)
		message -= frame_messages;
	auto trail = pen_sample(flags, change);
	const auto &sample = trail->back();
	const auto x = int32_t(std::floor(pen.x)), y = int32_t(std::floor(pen.y));
	Message input{pen.over, sample.id | uint64_t(framed ? pen.hit : sample.flags & 0xffff) << 16, place(x, y), message, sample.time, x, y};
	pen_last = trail;
	input.pen = trail;
	const uint32_t kinds = 0x1000 | (flags & (flag_down | flag_up) ? 4 : 2);
	if (flags & flag_update) {
		const auto thread = owner(pen.over);
		for (auto pending = messages.rbegin(); pending != messages.rend(); ++pending) {
			if (pending->thread != thread || !(pending->kinds & 0x1007))
				continue;
			if (pending->message != message || pending->window != pen.over || pending->wparam != input.wparam || !pending->pen ||
				pending->pen->size() >= longest_history)
				break;
			pending->pen->push_back(sample);
			pending->lparam = input.lparam;
			pending->time = input.time;
			pending->x = x;
			pending->y = y;
			pen_last = pending->pen;
			queue_changed(thread, kinds);
			return;
		}
	}
	queue(input, kinds);
}

// Moves the pen from the window it was over to another one, 0 for none; the first says goodbye before the other hears of it.
void NativeWindows::pen_over(uint64_t window, bool arrives)
{
	if (window == pen.over)
		return;
	queue_pen(pointer_leave, 0, 0);
	pen.over = window;
	pen.hit = 1;
	queue_pen(pointer_enter, arrives ? flag_new : 0, 0);
}

void NativeWindows::receive_pen(const DesktopEvent &event)
{
	if (!event.pen)
		return;
	const auto before = std::exchange(pen.state, *event.pen);
	const auto &now = pen.state;
	if (now.contact && !before.contact)
		pen.button = tip_button(now);
	if (now.in_range && !before.in_range)
		pen.id = pen.id >= 0xfffe ? 2 : pen.id + 1;
	++pen.frame;
	if ((menu_active() || !pen.held) && pen_as_mouse(event, now.contact != before.contact)) {
		pen.held = 0;
		pen_over(0, false);
		return;
	}
	// The program runs while it is asked about the point and the press, and may take input in: that comes after this.
	placing_pointer = true;
	try {
		place_pen(event, before);
	} catch (...) {
		placing_pointer = false;
		held_input.clear();
		throw;
	}
	release_held_input();
}
