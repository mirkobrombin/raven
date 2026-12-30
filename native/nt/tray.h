#pragma once

#include "desktop/tray_link.h"
#include "graphics/icon_bitmap.h"
#include "tray_protocol.h"

#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace raven {

// The icons the program put in the notification area, kept where the desktop's tray shows them (tray_protocol.h).
class TrayIcons {
public:
	// Its window and number, or the GUID it was given instead.
	using Name = std::tuple<uint64_t, uint32_t, std::string>;
	struct Icon {
		uint64_t window = 0;
		uint32_t id = 0, callback = 0, version = 0, number = 0;
		bool hidden = false, shown = false;
		std::string tip;
		std::optional<IconBitmap> picture;
		std::chrono::steady_clock::time_point clicked{};
	};
	// Posts a message to a window; false when it is gone. Watches a descriptor until the operation is done.
	using Post = std::function<bool(uint64_t window, uint32_t message, uint64_t wparam, uint64_t lparam)>;
	using Watch = std::function<void(std::function<bool()> operation, int descriptor)>;

	TrayIcons(std::string program, Post post, Watch watch) : program(std::move(program)), post(std::move(post)), watch(std::move(watch)) {}
	~TrayIcons();
	// Keeps what the tray tells apart from a change of an icon.
	std::unique_lock<std::recursive_mutex> hold() { return std::unique_lock(lock); }
	Icon *find(const Name &name);
	// Null when it is there already.
	Icon *add(const Name &name);
	void remove(const Name &name);
	// Shows the icon as it now is, or takes it away while it is hidden.
	void update(Icon &icon);
	// Reads what the tray told; true once it is gone.
	bool take();
	TrayLink link();

private:
	struct Message {
		uint64_t window;
		uint32_t message;
		uint64_t wparam, lparam;
	};

	bool connect();
	void read_answers();
	void send(const TrayRequest &request, const std::string &rest);
	void told(const TrayAnswer &answer);
	void tell(const Icon &icon, uint32_t event, int32_t x, int32_t y);

	std::string program;
	Post post;
	Watch watch;
	std::recursive_mutex lock;
	std::map<Name, Icon> icons;
	// What the program is to hear, posted once the lock is let go.
	std::vector<Message> heard;
	int socket = -1;
	bool tried = false;
	uint32_t numbered = 0;
	// The icon whose menu the tray waits for, and since when; the one whose menu it shows, and what came of it.
	uint32_t waits = 0, open = 0;
	std::chrono::steady_clock::time_point waits_since{};
	std::optional<uint32_t> answered;
};

}
