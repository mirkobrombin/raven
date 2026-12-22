#include "interfaces.h"
#include "kernel_context.h"
#include "network_tables.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cstring>
#include <linux/neighbour.h>
#include <optional>

// Interfaces by their many names, routes and neighbours of both families, and the calls that would change them, which take an administrator.

namespace raven {

namespace {

constexpr uint32_t error_access_denied = 5, error_invalid_parameter = 87, error_not_found = 1168;

// A row of a table with its fields at the places the structure gives them.
class Row {
public:
	explicit Row(size_t size) : bytes(size, 0) {}
	template <typename Value> Row &put(size_t at, Value value)
	{
		std::memcpy(bytes.data() + at, &value, sizeof value);
		return *this;
	}
	Row &put(size_t at, std::span<const uint8_t> value)
	{
		std::copy(value.begin(), value.end(), bytes.begin() + ptrdiff_t(at));
		return *this;
	}
	std::vector<uint8_t> bytes;
};

const HostInterface *interface_at(const std::vector<HostInterface> &interfaces, uint32_t index)
{
	const auto found = std::find_if(interfaces.begin(), interfaces.end(), [index](const HostInterface &entry) { return entry.index == index; });
	return found == interfaces.end() ? nullptr : &*found;
}

uint64_t luid_at(const std::vector<HostInterface> &interfaces, uint32_t index)
{
	const auto *entry = interface_at(interfaces, index);
	return entry ? interface_luid(entry->type, index) : 0;
}

// The interface a row names by its LUID, or by its index when that is zero.
std::optional<HostInterface> named_interface(const ApiCall &call, uint64_t luid_field, uint64_t index_field)
{
	const auto luid = call.load<uint64_t>(luid_field);
	const auto index = call.load<uint32_t>(index_field);
	for (const auto &entry : host_interfaces())
		if (luid ? interface_luid(entry.type, entry.index) == luid : index && entry.index == index)
			return entry;
	return std::nullopt;
}

// MIB_IPFORWARD_ROW2.
std::vector<uint8_t> route_row(const HostRoute &route, const std::vector<HostInterface> &interfaces)
{
	Row row(104);
	row.put(0, luid_at(interfaces, route.interface)).put(8, route.interface);
	row.put(12, socket_address(route.family, route.destination)).put(40, route.prefix);
	row.put(44, socket_address(route.family, route.gateway));
	// The route stays for ever; it was set by hand (MIB_IPPROTO_NETMGMT), or by the system when nothing is in between (MIB_IPPROTO_LOCAL).
	row.put(76, UINT32_MAX).put(80, UINT32_MAX).put(84, route.metric).put(88, route.indirect ? 3u : 2u);
	row.put(92, uint8_t(route.loopback)).put(95, uint8_t(1));
	return row.bytes;
}

// MIB_IPNET_ROW2.
std::vector<uint8_t> neighbour_row(const HostNeighbour &neighbour, const std::vector<HostInterface> &interfaces)
{
	// NL_NEIGHBOR_STATE: unreachable, incomplete, probe, delay, stale, reachable, permanent.
	const uint32_t state = neighbour.state & NUD_PERMANENT ? 6 : neighbour.state & NUD_REACHABLE ? 5 : neighbour.state & NUD_STALE ? 4 :
		neighbour.state & NUD_DELAY ? 3 : neighbour.state & NUD_PROBE ? 2 : neighbour.state & NUD_INCOMPLETE ? 1 : 0;
	Row row(88);
	row.put(0, socket_address(neighbour.family, neighbour.address)).put(28, neighbour.interface).put(32, luid_at(interfaces, neighbour.interface));
	row.put(40, std::span<const uint8_t>(neighbour.hardware)).put(72, uint32_t(neighbour.hardware.size())).put(76, state);
	return row.bytes;
}

// MIB_IPINTERFACE_ROW, with what Windows gives an interface nobody configured where the host has no such setting.
std::vector<uint8_t> interface_row(const HostInterface &entry, uint32_t family)
{
	Row row(168);
	row.put(0, uint16_t(family)).put(8, interface_luid(entry.type, entry.index)).put(16, entry.index).put(20, 65535u);
	row.put(32, 200u).put(36, 600u).put(44, uint8_t(1)).put(45, uint8_t(1));
	row.put(56, family == windows_inet6 ? 1u : 3u).put(60, 30000u).put(64, 1000u).put(68, 600000u);
	for (size_t level = 0; level < 16; ++level)
		row.put(80 + level * 4, level < 2 ? 0u : entry.index);
	row.put(144, 64u).put(148, entry.type == if_type_loopback ? 75u : 25u).put(152, entry.mtu);
	row.put(156, uint8_t(entry.status == 1)).put(158, uint8_t(entry.type != if_type_loopback)).put(159, uint8_t(entry.type != if_type_loopback));
	row.put(160, 30000u);
	return row.bytes;
}

std::u16string guid_text(std::span<const uint8_t> guid)
{
	static constexpr size_t order[] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
	std::u16string text = u"{";
	for (size_t at = 0; at < std::size(order); ++at) {
		if (at == 4 || at == 6 || at == 8 || at == 10)
			text += u'-';
		text += u"0123456789ABCDEF"[guid[order[at]] >> 4];
		text += u"0123456789ABCDEF"[guid[order[at]] & 15];
	}
	return text + u'}';
}

std::optional<std::array<uint8_t, 16>> guid_of(std::u16string_view text)
{
	static constexpr size_t order[] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
	std::array<uint8_t, 16> guid{};
	size_t digits = 0;
	if (text.size() != 38 || text.front() != u'{' || text.back() != u'}')
		return std::nullopt;
	for (size_t at = 1; at < 37; ++at) {
		if (at == 9 || at == 14 || at == 19 || at == 24) {
			if (text[at] != u'-')
				return std::nullopt;
			continue;
		}
		const auto digit = text[at] | 32;
		const int value = text[at] >= u'0' && text[at] <= u'9' ? text[at] - u'0' : digit >= 'a' && digit <= 'f' ? digit - 'a' + 10 : -1;
		if (value < 0)
			return std::nullopt;
		auto &byte = guid[order[digits / 2]];
		byte = uint8_t(byte << 4 | value);
		++digits;
	}
	return guid;
}

}

void register_route_api(ApiRegistry &registry, KernelContext &context)
{
	const auto family_of = [](const ApiCall &call, size_t at) { return call.u32(at) == 0 || call.u32(at) == windows_inet || call.u32(at) == windows_inet6; };
