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

}
