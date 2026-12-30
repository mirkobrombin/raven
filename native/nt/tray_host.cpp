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

}
