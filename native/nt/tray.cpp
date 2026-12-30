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

}
