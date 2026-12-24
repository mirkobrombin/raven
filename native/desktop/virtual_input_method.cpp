// An input method for the tests of composed text on the isolated compositor: it composes and settles the texts it is given, as the one of a
// Japanese desktop does when its user types. It speaks input-method-unstable-v2, whose requests are named here in the order the protocol
// numbers them.
//
// usage: raven-virtual-input-method STEP...
//   on               waits until the program takes text
//   off              waits until it takes none
//   compose=B:E:TEXT shows TEXT as being composed, with the cursor over its bytes from B to E
//   settle=TEXT      gives the program TEXT in place of what was being composed

#include <wayland-client.h>
#include <poll.h>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>

namespace {

const wl_interface *no_types[3] = {nullptr, nullptr, nullptr};
const wl_message method_requests[] = {
	{"commit_string", "s", no_types}, {"set_preedit_string", "sii", no_types}, {"delete_surrounding_text", "uu", no_types},
	{"commit", "u", no_types}, {"get_input_popup_surface", "no", no_types}, {"grab_keyboard", "n", no_types}, {"destroy", "", no_types}};
const wl_message method_events[] = {
	{"activate", "", no_types}, {"deactivate", "", no_types}, {"surrounding_text", "suu", no_types}, {"text_change_cause", "u", no_types},
	{"content_type", "uu", no_types}, {"done", "", no_types}, {"unavailable", "", no_types}};
const wl_interface method_interface = {"zwp_input_method_v2", 1, 7, method_requests, 7, method_events};
const wl_interface *create_types[2] = {&wl_seat_interface, &method_interface};
const wl_message manager_requests[] = {{"get_input_method", "on", create_types}, {"destroy", "", no_types}};
const wl_interface manager_interface = {"zwp_input_method_manager_v2", 1, 2, manager_requests, 0, nullptr};
enum : uint32_t { request_commit_string, request_set_preedit, request_commit = 3 };

struct State {
	wl_seat *seat = nullptr;
	wl_proxy *manager = nullptr;
	// What the compositor said since its last "done", and what was in effect then.
	bool next = false, active = false, unavailable = false;
	uint32_t done = 0;
};

struct MethodListener {
	void (*activate)(void *, wl_proxy *);
	void (*deactivate)(void *, wl_proxy *);
	void (*surrounding_text)(void *, wl_proxy *, const char *, uint32_t, uint32_t);
	void (*text_change_cause)(void *, wl_proxy *, uint32_t);
	void (*content_type)(void *, wl_proxy *, uint32_t, uint32_t);
	void (*done)(void *, wl_proxy *);
	void (*unavailable)(void *, wl_proxy *);
};

void global(void *data, wl_registry *registry, uint32_t name, const char *interface, uint32_t)
{
	auto &state = *static_cast<State *>(data);
	if (!std::strcmp(interface, wl_seat_interface.name) && !state.seat)
		state.seat = static_cast<wl_seat *>(wl_registry_bind(registry, name, &wl_seat_interface, 1));
	else if (!std::strcmp(interface, manager_interface.name))
		state.manager = static_cast<wl_proxy *>(wl_registry_bind(registry, name, &manager_interface, 1));
}

void global_gone(void *, wl_registry *, uint32_t) {}

// Handles what the compositor says until `ready` holds or the time is over.
template <typename Ready>
bool wait(wl_display *display, std::chrono::milliseconds time, Ready ready)
{
	const auto end = std::chrono::steady_clock::now() + time;
	while (!ready()) {
		const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(end - std::chrono::steady_clock::now()).count();
		if (left <= 0)
			return false;
		while (wl_display_prepare_read(display))
			wl_display_dispatch_pending(display);
		wl_display_flush(display);
		pollfd descriptor{wl_display_get_fd(display), POLLIN, 0};
		if (poll(&descriptor, 1, int(left)) > 0)
			wl_display_read_events(display);
		else
			wl_display_cancel_read(display);
		if (wl_display_dispatch_pending(display) < 0)
			return false;
	}
	return true;
}

}
