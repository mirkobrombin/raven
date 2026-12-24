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

int main(int argc, char **argv)
{
	using namespace std::chrono_literals;
	wl_display *display = wl_display_connect(nullptr);
	if (!display) {
		std::cerr << "no compositor to connect to\n";
		return 1;
	}
	State state;
	static const wl_registry_listener registry_listener{global, global_gone};
	wl_registry *registry = wl_display_get_registry(display);
	wl_registry_add_listener(registry, &registry_listener, &state);
	wl_display_roundtrip(display);
	if (!state.manager || !state.seat) {
		std::cerr << "the compositor takes no input methods\n";
		return 1;
	}
	wl_proxy *method = wl_proxy_marshal_flags(state.manager, 0, &method_interface, 1, 0, state.seat, nullptr);
	static MethodListener listener{
		[](void *data, wl_proxy *) { static_cast<State *>(data)->next = true; },
		[](void *data, wl_proxy *) { static_cast<State *>(data)->next = false; },
		[](void *, wl_proxy *, const char *, uint32_t, uint32_t) {}, [](void *, wl_proxy *, uint32_t) {},
		[](void *, wl_proxy *, uint32_t, uint32_t) {},
		[](void *data, wl_proxy *) {
			auto &self = *static_cast<State *>(data);
			self.active = self.next;
			++self.done;
		},
		[](void *data, wl_proxy *) { static_cast<State *>(data)->unavailable = true; }};
	wl_proxy_add_listener(method, reinterpret_cast<void (**)(void)>(&listener), &state);
	wl_display_roundtrip(display);
	std::cout << "ready" << std::endl;
	for (int index = 1; index < argc; ++index) {
		const std::string step = argv[index];
		bool well = !state.unavailable;
		if (step == "on" || step == "off") {
			well = well && wait(display, 20s, [&] { return state.active == (step == "on"); });
		} else {
			well = well && state.active;
			if (step.starts_with("compose=")) {
				char *rest = nullptr;
				const auto begin = int32_t(std::strtol(step.c_str() + 8, &rest, 10));
				const auto end = int32_t(std::strtol(rest + 1, &rest, 10));
				wl_proxy_marshal_flags(method, request_set_preedit, nullptr, 1, 0, rest + 1, begin, end);
			} else {
				wl_proxy_marshal_flags(method, request_commit_string, nullptr, 1, 0, step.c_str() + step.find('=') + 1);
			}
			wl_proxy_marshal_flags(method, request_commit, nullptr, 1, 0, state.done);
		}
		if (!well) {
			std::cerr << "cannot do " << step << (state.unavailable ? ": there is another input method" : "") << '\n';
			return 1;
		}
		std::cout << step << std::endl;
		// The time a program has to answer, as it has between the keys of a person.
		wait(display, 500ms, [] { return false; });
	}
	wl_display_disconnect(display);
	return 0;
}
