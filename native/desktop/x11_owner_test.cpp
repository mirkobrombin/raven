// The process of each window on an X server, as taskbars, window managers and xdotool read it: runs a program that shows a window with a
// shortcut menu open over it, and checks that both name the program's process in _NET_WM_PID and this host in WM_CLIENT_MACHINE.
//
// usage: x11_owner_test RAVEN PROGRAM

#include <xcb/xcb.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

xcb_atom_t atom(xcb_connection_t *connection, const char *name)
{
	xcb_intern_atom_reply_t *const reply = xcb_intern_atom_reply(connection,
		xcb_intern_atom(connection, 0, uint16_t(std::strlen(name)), name), nullptr);
	const xcb_atom_t value = reply ? reply->atom : xcb_atom_t(XCB_NONE);
	std::free(reply);
	return value;
}

// The bytes of a window's property, empty when it is missing or has another type or format.
std::string property(xcb_connection_t *connection, xcb_window_t window, xcb_atom_t name, xcb_atom_t type, uint8_t format)
{
	xcb_get_property_reply_t *const reply = xcb_get_property_reply(connection,
		xcb_get_property(connection, 0, window, name, type, 0, 64), nullptr);
	std::string value;
	if (reply && reply->type == type && reply->format == format)
		value.assign(static_cast<const char *>(xcb_get_property_value(reply)), size_t(xcb_get_property_value_length(reply)));
	std::free(reply);
	return value;
}

}

int main(int count, char **arguments)
{
	if (count != 3) {
		std::fputs("usage: x11_owner_test RAVEN PROGRAM\n", stderr);
		return 2;
	}
	xcb_connection_t *const connection = xcb_connect(nullptr, nullptr);
	if (xcb_connection_has_error(connection)) {
		std::fputs("x11_owner_test: no X server\n", stderr);
		return 1;
	}
	const xcb_window_t root = xcb_setup_roots_iterator(xcb_get_setup(connection)).data->root;
	const xcb_atom_t process_name = atom(connection, "_NET_WM_PID");
	char host[256] = {};
	::gethostname(host, sizeof host - 1);
	const pid_t child = ::fork();
	if (child == 0) {
		char run[] = "--run-process", native[] = "--execution=native", desktop[] = "--desktop=x11", timeout[] = "--timeout-ms=20000";
		char *const command[] = {arguments[1], run, native, desktop, timeout, arguments[2], nullptr};
		::execv(arguments[1], command);
		::_exit(127);
	}
	// The window and the menu, which no window manager handles.
	xcb_window_t shown[2] = {};
	int status = 0;
	bool ended = false;
	const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(15);
	while (!(shown[0] && shown[1]) && !ended && std::chrono::steady_clock::now() < limit) {
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
		ended = ::waitpid(child, &status, WNOHANG) != 0;
		xcb_query_tree_reply_t *const tree = xcb_query_tree_reply(connection, xcb_query_tree(connection, root), nullptr);
		if (!tree)
			continue;
		const xcb_window_t *const children = xcb_query_tree_children(tree);
		for (int index = 0; index < xcb_query_tree_children_length(tree); ++index) {
			xcb_get_window_attributes_reply_t *const attributes = xcb_get_window_attributes_reply(connection,
				xcb_get_window_attributes(connection, children[index]), nullptr);
			if (attributes && attributes->map_state == XCB_MAP_STATE_VIEWABLE)
				shown[attributes->override_redirect ? 1 : 0] = children[index];
			std::free(attributes);
		}
		std::free(tree);
	}
	bool passed = true;
	for (int popup = 0; popup < 2; ++popup) {
		const char *const label = popup ? "menu" : "window";
		if (!shown[popup]) {
			std::fprintf(stderr, "x11_owner_test: the program showed no %s\n", label);
			passed = false;
			continue;
		}
		const std::string process = property(connection, shown[popup], process_name, XCB_ATOM_CARDINAL, 32);
		const std::string machine = property(connection, shown[popup], XCB_ATOM_WM_CLIENT_MACHINE, XCB_ATOM_STRING, 8);
		uint32_t number = 0;
		if (process.size() == sizeof number)
			std::memcpy(&number, process.data(), sizeof number);
		const bool right = number == uint32_t(child) && machine == host;
		std::fprintf(right ? stdout : stderr, "%s: process %u of %d, host \"%s\" of \"%s\"\n", label, number, int(child), machine.c_str(), host);
		passed = passed && right;
	}
	if (!ended) {
		::kill(child, SIGTERM);
		::waitpid(child, &status, 0);
	}
	xcb_disconnect(connection);
	return passed ? 0 : 1;
}
