#include "windows.h"

#include <algorithm>
#include <utility>

namespace raven {

namespace {

constexpr uint32_t ex_topmost = 8, ex_tool_window = 0x80, ex_no_activate = 0x08000000, style_disabled = 0x08000000, style_minimized = 0x20000000;
constexpr uint64_t on_top = 0, at_bottom = 1, topmost = UINT64_MAX, not_topmost = UINT64_MAX - 1;

}

bool NativeWindows::owned_by(uint64_t window, uint64_t owner) const
{
	const auto *at = std::as_const(objects).window(window);
	for (unsigned depth = 0; at && at->owner && depth < 64; ++depth) {
		const auto root = objects.window_root(at->owner);
		if (root == owner)
			return true;
		at = std::as_const(objects).window(root);
	}
	return false;
}

// Puts a top-level window where SetWindowPos asks: on top, at the bottom, below another window, or in or out of the windows that stay
// above all others. The windows it owns stay above it, and it stays above its owner. The compositor stacks the host windows itself, but
// WindowFromPoint and GetWindow answer from this order.
void NativeWindows::stack_window(uint64_t handle, uint64_t after)
{
	// HWND_TOPMOST and HWND_NOTOPMOST of a 32-bit program.
	if (process.mode() == NativeMode::x86 && after >= UINT32_MAX - 1)
		after |= uint64_t(UINT32_MAX) << 32;
	const auto stays_above = [this](uint64_t window) {
		const auto *record = std::as_const(objects).window(window);
		return record && (record->ex_style & ex_topmost);
	};
	auto line = top_level_windows();
	std::vector<uint64_t> owners, owned;
	for (const auto window : line) {
		if (window != handle && owned_by(window, handle))
			owned.push_back(window);
		else if (window != handle && owned_by(handle, window))
			owners.push_back(window);
	}
	const bool was = stays_above(handle);
	const bool below = after != on_top && after != at_bottom && after != topmost && after != not_topmost && after != handle &&
		std::find(line.begin(), line.end(), after) != line.end();
	if (after == not_topmost && !was)
		return;
	bool is = after == topmost || (was && after != not_topmost && after != at_bottom);
	if (below) {
		// Above any of the windows that stay above the others, it is one of them.
		const auto lowest = std::find_if(line.begin(), line.end(), [&](uint64_t window) { return window != handle && stays_above(window); });
		is = stays_above(after) && (was || *lowest != after);
	}
	// Nothing lies between a window and its owner that stays above all others but such windows.
	if (after != at_bottom && after != not_topmost && std::any_of(owners.begin(), owners.end(), stays_above))
		is = true;
	const auto mark = [&](uint64_t window) {
		if (auto *record = objects.window(window))
			record->ex_style = is ? record->ex_style | ex_topmost : record->ex_style & ~ex_topmost;
	};
	// What a window owns goes in and out with it; its owners only out.
	mark(handle);
	if (is != was || after == topmost)
		std::for_each(owned.begin(), owned.end(), mark);
	if (!is && was)
		std::for_each(owners.begin(), owners.end(), mark);
	// Without the window, those that stay above all others last.
	std::erase(line, handle);
	const auto split = [&] { return std::stable_partition(line.begin(), line.end(), [&](uint64_t window) { return !stays_above(window); }); };
	const auto first_above = split();
	auto place = below ? std::find(line.begin(), line.end(), after) : after == at_bottom ? line.begin() : is ? line.end() : first_above;
	for (const auto owner : owners)
		place = std::max(place, std::find(line.begin(), line.end(), owner) + 1);
	const auto at = size_t(place - line.begin());
	line.insert(place, handle);
	// The windows it owns that lie below it climb over it, or all of them when it comes to the top.
	const bool raised = !below && after != at_bottom;
	std::vector<uint64_t> climbing;
	for (const auto window : owned)
		if (raised || std::find(line.begin(), line.begin() + ptrdiff_t(at), window) != line.begin() + ptrdiff_t(at))
			climbing.push_back(window);
	for (const auto window : climbing)
		std::erase(line, window);
	line.insert(std::find(line.begin(), line.end(), handle) + 1, climbing.begin(), climbing.end());
	split();
	for (const auto window : line)
		objects.restack(window, true);
}

bool NativeWindows::press_reaches(uint64_t window, uint16_t hit, uint32_t message)
{
	const auto root = objects.window_root(window);
	const auto *top = std::as_const(objects).window(root);
	if (!top || (top->style & style_disabled))
		return true;
	// MA_ACTIVATE, MA_ACTIVATEANDEAT, MA_NOACTIVATE and MA_NOACTIVATEANDEAT.
	const auto answer = send(window, 0x21, root, hit | uint64_t(message) << 16);
	top = std::as_const(objects).window(root);
	if ((answer == 1 || answer == 2) && top && active != root && !(top->ex_style & ex_no_activate)) {
		const struct Pressing {
			bool &flag;
			~Pressing() { flag = false; }
		} guard{pressing};
		pressing = true;
		activate(root);
	}
	return answer != 2 && answer != 4;
}

// The window that becomes active when one goes away: its owner, or the one that was active before it. Without either, the highest one of
// the thread that a click would activate; tool windows are passed over.
uint64_t NativeWindows::successor(uint64_t leaving) const
{
	const auto *window = std::as_const(objects).window(leaving);
	if (!window)
		return 0;
	const auto ready = [&](uint64_t handle) {
		const auto *record = std::as_const(objects).window(handle);
		return record && handle != leaving && !record->destroying && record->visible && !(record->style & (style_disabled | style_minimized));
	};
	if (const auto owner = window->owner ? objects.window_root(window->owner) : 0; owner && ready(owner))
		return owner;
	if (const auto before = window->active_before; before && std::as_const(objects).window(before))
		return ready(before) && !owned_by(before, leaving) ? before : 0;
	const auto line = top_level_windows();
	const auto found = std::find_if(line.rbegin(), line.rend(), [&](uint64_t handle) {
		const auto *record = std::as_const(objects).window(handle);
		return ready(handle) && record->thread == window->thread && !record->message_only && !(record->ex_style & (ex_tool_window | ex_no_activate)) &&
			!owned_by(handle, leaving);
	});
	return found == line.rend() ? 0 : *found;
}

}
