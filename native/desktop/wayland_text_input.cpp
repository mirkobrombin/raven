#include "wayland_text_input.h"

#include "text-input-unstable-v3-client-protocol.h"

#include <algorithm>
#include <utility>

namespace raven {

WaylandTextInput::WaylandTextInput(std::function<void(TextComposition)> composed) : composed(std::move(composed)) {}

WaylandTextInput::~WaylandTextInput()
{
	if (input)
		zwp_text_input_v3_destroy(input);
	if (manager)
		zwp_text_input_manager_v3_destroy(manager);
}

void WaylandTextInput::bind(wl_registry *registry, uint32_t name)
{
	manager = static_cast<zwp_text_input_manager_v3 *>(wl_registry_bind(registry, name, &zwp_text_input_manager_v3_interface, 1));
	watch();
}

void WaylandTextInput::use_seat(wl_seat *given)
{
	seat = given;
	watch();
}

void WaylandTextInput::watch()
{
	if (!manager || !seat || input)
		return;
	input = zwp_text_input_manager_v3_get_text_input(manager, seat);
	static const zwp_text_input_v3_listener listener{
		[](void *data, zwp_text_input_v3 *, wl_surface *) {
			auto &self = *static_cast<WaylandTextInput *>(data);
			self.entered = true;
			if (self.wanted)
				self.enable();
		},
		[](void *data, zwp_text_input_v3 *, wl_surface *) {
			auto &self = *static_cast<WaylandTextInput *>(data);
			self.disable();
			self.entered = false;
		},
		[](void *data, zwp_text_input_v3 *, const char *text, int32_t begin, int32_t end) {
			auto &pending = static_cast<WaylandTextInput *>(data)->pending;
			pending.preedit = text ? text : "";
			pending.cursor_begin = begin;
			pending.cursor_end = end;
		},
		[](void *data, zwp_text_input_v3 *, const char *text) { static_cast<WaylandTextInput *>(data)->pending.committed = text ? text : ""; },
		// The text around the cursor is never given, so there is none to delete.
		[](void *, zwp_text_input_v3 *, uint32_t, uint32_t) {},
		[](void *data, zwp_text_input_v3 *, uint32_t serial) { static_cast<WaylandTextInput *>(data)->finish(serial); }};
	zwp_text_input_v3_add_listener(input, &listener, this);
}

void WaylandTextInput::commit()
{
	zwp_text_input_v3_commit(input);
	++commits;
}

void WaylandTextInput::enable()
{
	const auto &area = *wanted;
	if (!enabled) {
		zwp_text_input_v3_enable(input);
		zwp_text_input_v3_set_content_type(input, ZWP_TEXT_INPUT_V3_CONTENT_HINT_NONE, ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_NORMAL);
		enabled = true;
	}
	zwp_text_input_v3_set_cursor_rectangle(input, area[0], area[1], std::max(area[2] - area[0], 1), std::max(area[3] - area[1], 1));
	commit();
}

void WaylandTextInput::disable()
{
	pending = {};
	composing = false;
	if (!enabled)
		return;
	zwp_text_input_v3_disable(input);
	commit();
	enabled = false;
	since = commits;
}

void WaylandTextInput::place(const std::optional<std::array<int32_t, 4>> &area, bool restart)
{
	wanted = area;
	if (!input || !entered)
		return;
	if (!wanted || restart)
		disable();
	if (wanted)
		enable();
}

void WaylandTextInput::finish(uint32_t serial)
{
	auto update = std::exchange(pending, {});
	if (!enabled || int32_t(serial - since) < 0)
		return;
	// Each such event replaces the whole of what is being composed, and many say that there is still nothing.
	if (update.committed.empty() && update.preedit.empty() && !composing)
		return;
	composing = !update.preedit.empty();
	composed(std::move(update));
}

}
