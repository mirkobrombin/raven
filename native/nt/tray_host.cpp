#include "tray_host.h"
#include "tray_item.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <map>
#include <memory>
#include <optional>
#include <poll.h>
#include <sys/socket.h>

namespace raven {

namespace {

// Takes the parts of a message in order; whatever lies past its end makes it broken.
struct Parts {
	const std::string &bytes;
	size_t at = 0;
	bool whole = true;

	std::string take(size_t length)
	{
		whole = whole && length <= bytes.size() - at;
		if (!whole)
			return {};
		at += length;
		return bytes.substr(at - length, length);
	}
	template <typename Record> Record record()
	{
		Record value{};
		const auto taken = take(sizeof value);
		std::memcpy(&value, taken.data(), taken.size());
		return value;
	}
};

struct Order {
	TrayRequest request;
	TrayItem::Look look;
	std::vector<TrayMenu::Entry> entries;
};

std::optional<Order> read_order(const std::string &bytes)
{
	Parts parts{bytes};
	Order order;
	order.request = parts.record<TrayRequest>();
	const auto &request = order.request;
	if (request.width > tray_largest_picture || request.height > tray_largest_picture || request.entries > tray_most_entries)
		return std::nullopt;
	const auto picture = parts.take(size_t(request.width) * request.height * 4);
	if (!picture.empty()) {
		order.look.width = request.width;
		order.look.height = request.height;
		order.look.picture.assign(picture.begin(), picture.end());
	}
	order.look.program = bus_text(parts.take(request.program));
	order.look.tip = bus_text(parts.take(request.tip));
	for (uint32_t index = 0; parts.whole && index < request.entries; ++index) {
		const auto entry = parts.record<TrayMenuEntry>();
		if (entry.owner > index)
			return std::nullopt;
		order.entries.push_back({entry.owner, entry.flags, tray_label(bus_text(parts.take(entry.length)))});
	}
	return parts.whole ? std::optional(std::move(order)) : std::nullopt;
}

}

int serve_tray(int socket)
{
	const auto *const bus = BusLibrary::load();
	if (!bus)
		return 1;
	std::map<uint32_t, std::unique_ptr<TrayItem>> items;
	uint32_t numbered = 0;
	const auto obey = [&](Order order) {
		const auto icon = order.request.icon;
		const auto found = items.find(icon);
		if (order.request.kind == TrayAsk::remove) {
			items.erase(icon);
		} else if (order.request.kind == TrayAsk::menu && found != items.end()) {
			found->second->show(std::move(order.entries));
		} else if (order.request.kind == TrayAsk::show && found != items.end()) {
			found->second->change(std::move(order.look));
		} else if (order.request.kind == TrayAsk::show && items.size() < tray_most_icons) {
			auto item = std::make_unique<TrayItem>(*bus, ++numbered, std::move(order.look), [socket, icon](TrayTold kind, int32_t x, int32_t y, uint32_t entry) {
				const TrayAnswer answer{kind, icon, x, y, entry};
				::send(socket, &answer, sizeof answer, MSG_NOSIGNAL | MSG_DONTWAIT);
			});
			if (item->connected())
				items.emplace(icon, std::move(item));
		}
	};
	for (;;) {
		auto due = TrayItem::Clock::time_point::max();
		std::vector<pollfd> watched{{socket, POLLIN, 0}};
		for (const auto &[icon, item] : items) {
			item->serve();
			due = std::min(due, item->due());
			watched.push_back({item->descriptor(), POLLIN, 0});
		}
		int patience = -1;
		if (due != TrayItem::Clock::time_point::max())
			patience = int(std::max<int64_t>(0, std::chrono::duration_cast<std::chrono::milliseconds>(due - TrayItem::Clock::now()).count() + 1));
		if (::poll(watched.data(), watched.size(), patience) < 0 && errno != EINTR)
			return 1;
		if (!watched.front().revents)
			continue;
		std::string bytes(tray_message, '\0');
		const auto length = ::recv(socket, bytes.data(), bytes.size(), MSG_DONTWAIT);
		if (length == 0 || (length < 0 && errno != EINTR && errno != EAGAIN))
			return 0;
		if (length < 0)
			continue;
		bytes.resize(size_t(length));
		if (auto order = read_order(bytes))
			obey(std::move(*order));
	}
}

}
