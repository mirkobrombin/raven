#include "tray.h"

#include "confine.h"
#include "text.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>

namespace raven {

using namespace std::chrono_literals;

namespace {

constexpr uint32_t left_down = 0x201, left_up = 0x202, left_twice = 0x203, right_down = 0x204, right_up = 0x205, middle_down = 0x207,
	middle_up = 0x208, context_menu = 0x7b, icon_selected = 0x400;

template <typename Record> void append(std::string &bytes, const Record &record)
{
	bytes.append(reinterpret_cast<const char *>(&record), sizeof record);
}

// Alpha, red, green and blue of each pixel, as the tray takes a picture.
std::string picture_bytes(const IconBitmap &image)
{
	std::string bytes;
	for (size_t at = 0; at < size_t(image.color.width) * image.color.height; ++at) {
		const auto *const pixel = &image.color.rgba[at * 4];
		bytes.push_back(char(image.has_alpha ? pixel[3] : image.and_mask[at] ? 0 : 255));
		bytes.append(reinterpret_cast<const char *>(pixel), 3);
	}
	return bytes;
}

}

TrayIcons::~TrayIcons()
{
	if (socket >= 0)
		::close(socket);
}

TrayIcons::Icon *TrayIcons::find(const Name &name)
{
	const std::lock_guard held(lock);
	const auto found = icons.find(name);
	return found == icons.end() ? nullptr : &found->second;
}

TrayIcons::Icon *TrayIcons::add(const Name &name)
{
	const std::lock_guard held(lock);
	const auto [place, fresh] = icons.try_emplace(name);
	if (!fresh)
		return nullptr;
	place->second.number = ++numbered;
	return &place->second;
}

void TrayIcons::remove(const Name &name)
{
	const std::lock_guard held(lock);
	const auto found = icons.find(name);
	if (found == icons.end())
		return;
	found->second.hidden = true;
	update(found->second);
	icons.erase(found);
}

// Asks for the process that shows the icons, once: a desktop without one stays without.
bool TrayIcons::connect()
{
	if (tried)
		return socket >= 0;
	tried = true;
	socket = open_tray();
	if (socket >= 0)
		watch([this] { return take(); }, socket);
	return socket >= 0;
}

void TrayIcons::send(const TrayRequest &request, const std::string &rest)
{
	std::string bytes;
	append(bytes, request);
	bytes += rest;
	if (bytes.size() > tray_message || !connect())
		return;
	pollfd entry{socket, POLLOUT, 0};
	if (::poll(&entry, 1, 200) > 0)
		::send(socket, bytes.data(), bytes.size(), MSG_NOSIGNAL | MSG_DONTWAIT);
}

void TrayIcons::update(Icon &icon)
{
	const std::lock_guard held(lock);
	if (icon.hidden) {
		if (icon.shown)
			send({TrayAsk::remove, icon.number, 0, 0, 0, 0, 0}, {});
		if (open == icon.number)
			answered = 0;
		icon.shown = false;
		return;
	}
	icon.shown = true;
	const auto picture = icon.picture ? picture_bytes(*icon.picture) : std::string();
	send({TrayAsk::show, icon.number, icon.picture ? icon.picture->color.width : 0, icon.picture ? icon.picture->color.height : 0,
		uint32_t(program.size()), uint32_t(icon.tip.size()), 0}, picture + program + icon.tip);
}

bool TrayIcons::take()
{
	std::vector<Message> messages;
	bool gone;
	{
		const std::lock_guard held(lock);
		read_answers();
		messages.swap(heard);
		gone = socket < 0;
	}
	// The window manager's lock comes before the tray's, never after it.
	for (const auto &message : messages)
		post(message.window, message.message, message.wparam, message.lparam);
	return gone;
}

void TrayIcons::read_answers()
{
	while (socket >= 0) {
		TrayAnswer answer;
		const auto length = ::recv(socket, &answer, sizeof answer, MSG_DONTWAIT);
		if (length == ssize_t(sizeof answer)) {
			told(answer);
		} else if (length < 0 && errno == EAGAIN) {
			return;
		} else if (length >= 0 || errno != EINTR) {
			::close(socket);
			socket = -1;
			answered = 0;
		}
	}
}

// The mouse messages come under every version. From version 3 on the program also hears of what the click means, and from version 4 on the
// message carries the place and the icon beside the event.
void TrayIcons::tell(const Icon &icon, uint32_t event, int32_t x, int32_t y)
{
	if (!icon.callback)
		return;
	if (icon.version >= 4)
		heard.push_back({icon.window, icon.callback, uint16_t(x) | uint64_t(uint16_t(y)) << 16, event | uint64_t(uint16_t(icon.id)) << 16});
	else
		heard.push_back({icon.window, icon.callback, icon.id, event});
}

void TrayIcons::told(const TrayAnswer &answer)
{
	if (answer.kind == TrayTold::chosen || answer.kind == TrayTold::closed) {
		if (open == answer.icon)
			answered = answer.kind == TrayTold::chosen ? answer.entry : 0;
		return;
	}
	const auto found = std::find_if(icons.begin(), icons.end(), [&](const auto &item) { return item.second.number == answer.icon; });
	if (found == icons.end())
		return;
	auto &icon = found->second;
	const bool drawn = answer.x == tray_drawn;
	const int32_t x = drawn ? 0 : answer.x, y = drawn ? 0 : answer.y;
	if (answer.kind == TrayTold::menu_wanted) {
		if (drawn) {
			waits = icon.number;
			waits_since = std::chrono::steady_clock::now();
		}
		tell(icon, right_down, x, y);
		tell(icon, right_up, x, y);
		if (icon.version >= 3)
			tell(icon, context_menu, x, y);
	} else if (answer.kind == TrayTold::middle) {
		tell(icon, middle_down, x, y);
		tell(icon, middle_up, x, y);
	} else if (answer.kind == TrayTold::activated) {
		// The tray tells of each click alone: two in a row are what Windows calls a double click.
		const auto now = std::chrono::steady_clock::now();
		const bool twice = now - icon.clicked < 500ms;
		icon.clicked = twice ? std::chrono::steady_clock::time_point{} : now;
		tell(icon, twice ? left_twice : left_down, x, y);
		tell(icon, left_up, x, y);
		if (icon.version >= 3)
			tell(icon, icon_selected, x, y);
	}
}

TrayLink TrayIcons::link()
{
	return {[this] {
		const std::lock_guard held(lock);
		open = std::exchange(waits, 0);
		answered.reset();
		return open && socket >= 0 && std::chrono::steady_clock::now() - waits_since < 3s;
	}, [this](const std::vector<TrayMenuItem> &items) {
		const std::lock_guard held(lock);
		std::string bytes;
		uint32_t count = 0;
		for (const auto &item : items) {
			const auto text = to_utf8(item.text.substr(0, 256));
			if (count == tray_most_entries || bytes.size() + text.size() + 256 > tray_message)
				break;
			append(bytes, TrayMenuEntry{item.owner, item.flags, uint32_t(text.size())});
			bytes += text;
			++count;
		}
		send({TrayAsk::menu, open, 0, 0, 0, 0, count}, bytes);
	}, [this] {
		take();
		const std::lock_guard held(lock);
		return answered;
	}};
}

}
