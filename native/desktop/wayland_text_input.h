#pragma once

#include "presentation.h"

#include <functional>
#include <optional>

struct wl_registry;
struct wl_seat;
struct wl_surface;
struct zwp_text_input_manager_v3;
struct zwp_text_input_v3;

namespace raven {

// The input method of a Wayland desktop, through the compositor (text-input-unstable-v3). The requests it makes go out with the next flush
// of the connection.
class WaylandTextInput {
public:
	explicit WaylandTextInput(std::function<void(TextComposition)> composed);
	~WaylandTextInput();
	WaylandTextInput(const WaylandTextInput &) = delete;
	WaylandTextInput &operator=(const WaylandTextInput &) = delete;

	void bind(wl_registry *registry, uint32_t name);
	void use_seat(wl_seat *seat);
	// Where the surface that has the keyboard takes text, or that it takes none. `restart` drops what is being composed.
	void place(const std::optional<std::array<int32_t, 4>> &area, bool restart);

private:
	void watch();
	void enable();
	void disable();
	void commit();
	void finish(uint32_t serial);

	std::function<void(TextComposition)> composed;
	zwp_text_input_manager_v3 *manager = nullptr;
	zwp_text_input_v3 *input = nullptr;
	wl_seat *seat = nullptr;
	std::optional<std::array<int32_t, 4>> wanted;
	bool entered = false, enabled = false, composing = false;
	// How many states were committed, and how many when the last composition was dropped: what the compositor says of an earlier one is
	// about text that is gone.
	uint32_t commits = 0, since = 0;
	TextComposition pending;
};

}
