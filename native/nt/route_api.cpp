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

	// ---- names of interfaces; the GUID and the alias are the ones mib_if_row2 gives ----
	registry.add("ConvertInterfaceLuidToGuid", 2, [](ApiCall &call) {
		const auto entry = call[0] && call[1] ? named_interface(call, call[0], call[0]) : std::nullopt;
		if (entry) {
			const auto row = mib_if_row2(*entry);
			call.write(call[1], std::span(row).subspan(12, 16));
		}
		call.ret(!call[0] || !call[1] ? error_invalid_parameter : entry ? 0 : 2);
	});
	registry.add("ConvertInterfaceGuidToLuid", 2, [](ApiCall &call) {
		if (!call[0] || !call[1]) {
			call.ret(error_invalid_parameter);
			return;
		}
		const auto guid = call.read(call[0], 16);
		for (const auto &entry : host_interfaces())
			if (const auto row = mib_if_row2(entry); std::equal(guid.begin(), guid.end(), row.begin() + 12)) {
				call.store<uint64_t>(call[1], interface_luid(entry.type, entry.index));
				call.ret(0);
				return;
			}
		call.ret(2);
	});
	registry.add("ConvertInterfaceLuidToAlias", 3, [](ApiCall &call) {
		const auto entry = call[0] && call[1] ? named_interface(call, call[0], call[0]) : std::nullopt;
		if (!entry || call[2] <= entry->name.size()) {
			call.ret(entry ? 8 : call[0] && call[1] ? 2 : error_invalid_parameter);
			return;
		}
		call.put_wide(call[1], std::u16string(entry->name.begin(), entry->name.end()), size_t(call[2]));
		call.ret(0);
	});
	registry.add("ConvertInterfaceAliasToLuid", 2, [](ApiCall &call) {
		if (!call[0] || !call[1]) {
			call.ret(error_invalid_parameter);
			return;
		}
		const auto alias = call.wide(call[0], 257);
		for (const auto &entry : host_interfaces())
			if (std::u16string(entry.name.begin(), entry.name.end()) == alias) {
				call.store<uint64_t>(call[1], interface_luid(entry.type, entry.index));
				call.ret(0);
				return;
			}
		call.ret(123);
	});
	for (const bool wide : {false, true}) {
		registry.add(wide ? "ConvertGuidToStringW" : "ConvertGuidToStringA", 3, [wide](ApiCall &call) {
			const auto text = guid_text(call.read(call[0], 16));
			if (call.u32(2) <= text.size()) {
				call.ret(122);
				return;
			}
			if (wide)
				call.put_wide(call[1], text, call.u32(2));
			else
				call.put_narrow(call[1], std::string(text.begin(), text.end()), call.u32(2));
			call.ret(0);
		});
		registry.add(wide ? "ConvertStringToGuidW" : "ConvertStringToGuidA", 2, [wide](ApiCall &call) {
			std::u16string text;
			if (wide) {
				text = call.wide(call[0], 64);
			} else {
				const auto narrow = call.narrow(call[0], 64);
				text.assign(narrow.begin(), narrow.end());
			}
			const auto guid = guid_of(text);
			if (guid)
				call.write(call[1], *guid);
			call.ret(guid ? 0 : error_invalid_parameter);
		});
	}
	// GetAdapterIndex(\DEVICE\TCPIP_{GUID}, index).
	registry.add("GetAdapterIndex", 2, [](ApiCall &call) {
		const auto name = call.wide(call[0], 257);
		const auto start = name.find(u'{');
		const auto guid = start == std::u16string::npos ? std::nullopt : guid_of(std::u16string_view(name).substr(start));
		for (const auto &entry : host_interfaces())
			if (const auto row = mib_if_row2(entry); guid && std::equal(guid->begin(), guid->end(), row.begin() + 12)) {
				call.store<uint32_t>(call[1], entry.index);
				call.ret(0);
				return;
			}
		call.ret(2);
	});
	registry.add("GetIfEntry2Ex", 2, [&registry](ApiCall &call) {
		auto plain = call.with({call[1]});
		registry.find("GetIfEntry2")->second(plain);
		call.ret(plain.result);
	});

	// ---- routes, neighbours, interfaces and addresses ----
	registry.add("GetIpForwardTable2", 2, [=, &context](ApiCall &call) {
		if (!call[1] || !family_of(call, 0)) {
			call.ret(error_invalid_parameter);
			return;
		}
		const auto interfaces = host_interfaces();
		std::vector<std::vector<uint8_t>> rows;
		for (const auto &route : host_routes(call.u32(0)))
			rows.push_back(route_row(route, interfaces));
		give_mib_table(call, context.allocator, call[1], rows);
	});
	// GetIpForwardEntry2 finds the route by its interface, destination and next hop.
	registry.add("GetIpForwardEntry2", 1, [](ApiCall &call) {
		const auto entry = call[0] ? named_interface(call, call[0], call[0] + 8) : std::nullopt;
		if (!entry) {
			call.ret(call[0] ? 2 : error_invalid_parameter);
			return;
		}
		const auto wanted = call.read(call[0] + 12, 60);
		const auto interfaces = host_interfaces();
		for (const auto &route : host_routes(0)) {
			const auto row = route_row(route, interfaces);
			// The prefix with its length, then the next hop; what fills the structure up says nothing.
			if (route.interface == entry->index && std::equal(wanted.begin(), wanted.begin() + 29, row.begin() + 12) &&
				std::equal(wanted.begin() + 32, wanted.end(), row.begin() + 44)) {
				call.write(call[0], row);
				call.ret(0);
				return;
			}
		}
		call.ret(error_not_found);
	});
	registry.add("GetIpNetTable2", 2, [=, &context](ApiCall &call) {
		if (!call[1] || !family_of(call, 0)) {
			call.ret(error_invalid_parameter);
			return;
		}
		const auto interfaces = host_interfaces();
		std::vector<std::vector<uint8_t>> rows;
		for (const auto &neighbour : host_neighbours(call.u32(0)))
			rows.push_back(neighbour_row(neighbour, interfaces));
		give_mib_table(call, context.allocator, call[1], rows);
	});
	registry.add("GetIpNetEntry2", 1, [](ApiCall &call) {
		const auto entry = call[0] ? named_interface(call, call[0] + 32, call[0] + 28) : std::nullopt;
		if (!entry) {
			call.ret(call[0] ? 2 : error_invalid_parameter);
			return;
		}
		const auto wanted = call.read(call[0], 28);
		const auto interfaces = host_interfaces();
		for (const auto &neighbour : host_neighbours(wanted[0]))
			if (const auto row = neighbour_row(neighbour, interfaces); neighbour.interface == entry->index && std::equal(wanted.begin(), wanted.end(), row.begin())) {
				call.write(call[0], row);
				call.ret(0);
				return;
			}
		call.ret(error_not_found);
	});
	registry.add("GetIpInterfaceTable", 2, [=, &context](ApiCall &call) {
		if (!call[1] || !family_of(call, 0)) {
			call.ret(error_invalid_parameter);
			return;
		}
		std::vector<std::vector<uint8_t>> rows;
		const auto interfaces = host_interfaces();
		for (const auto family : {windows_inet, windows_inet6}) {
			if (call.u32(0) && call.u32(0) != family)
				continue;
			// An interface without an address of the family does not speak it.
			const auto addresses = host_addresses(family);
			for (const auto &entry : interfaces)
				if (std::any_of(addresses.begin(), addresses.end(), [&](const HostAddress &address) { return address.interface == entry.index; }))
					rows.push_back(interface_row(entry, family));
		}
		give_mib_table(call, context.allocator, call[1], rows);
	});
	registry.add("GetIpInterfaceEntry", 1, [](ApiCall &call) {
		const uint32_t family = call[0] ? call.load<uint16_t>(call[0]) : 0;
		if (family != windows_inet && family != windows_inet6) {
			call.ret(error_invalid_parameter);
			return;
		}
		const auto entry = named_interface(call, call[0] + 8, call[0] + 16);
		if (entry)
			call.write(call[0], interface_row(*entry, family));
		call.ret(entry ? 0 : error_not_found);
	});
	registry.add("InitializeIpInterfaceEntry", 1, [](ApiCall &call) { call.write(call[0], Row(168).bytes); });
	registry.add("InitializeIpForwardEntry", 1, [](ApiCall &call) {
		call.write(call[0], Row(104).put(76, UINT32_MAX).put(80, UINT32_MAX).put(84, UINT32_MAX).put(88, 3u).put(95, uint8_t(1)).bytes);
	});
	registry.add("InitializeUnicastIpAddressEntry", 1, [](ApiCall &call) {
		call.write(call[0], Row(80).put(44, 1u << 4).put(48, 1u << 4).put(52, UINT32_MAX).put(56, UINT32_MAX).put(60, uint8_t(255)).bytes);
	});
	registry.add("GetUnicastIpAddressEntry", 1, [](ApiCall &call) {
		if (!call[0]) {
			call.ret(error_invalid_parameter);
			return;
		}
		const auto entry = named_interface(call, call[0] + 32, call[0] + 40);
		const auto wanted = call.read(call[0], 28);
		for (const auto &address : host_addresses(wanted[0])) {
			const size_t start = address.family == windows_inet6 ? 8 : 4, size = address.family == windows_inet6 ? 16 : 4;
			if (!entry || address.interface != entry->index || !std::equal(address.address.begin(), address.address.begin() + ptrdiff_t(size), wanted.begin() + ptrdiff_t(start)))
				continue;
			// Preferred, and for ever, as GetUnicastIpAddressTable gives it.
			Row row(80);
			row.put(0, socket_address(address.family, address.address, 0, address.scope)).put(32, interface_luid(entry->type, entry->index));
			row.put(40, entry->index).put(52, UINT32_MAX).put(56, UINT32_MAX).put(60, address.prefix).put(64, 4u).put(68, address.scope);
			call.write(call[0], row.bytes);
			call.ret(0);
			return;
		}
		call.ret(error_not_found);
	});

	// ---- changes ----
	// Notify(family, callback, context, whether to call at once, handle): the callback runs once with nothing in it when asked for
	// (MibInitialNotification). Later changes of the host's network are not told.
	const auto notify = [=, &context](ApiCall &call) {
		if (!call[1] || !call[4] || !family_of(call, 0)) {
			call.ret(error_invalid_parameter);
			return;
		}
		call.store_pointer(call[4], 0x6e746600);
		if (call.u32(3) & 0xff) {
			const uint64_t arguments[] = {call[2], 0, 3};
			if (const auto result = context.call(call[1], arguments); result.stop != NativeStop::returned)
				throw result;
		}
		call.ret(0);
	};
	for (const auto *name : {"NotifyIpInterfaceChange", "NotifyRouteChange2", "NotifyUnicastIpAddressChange"})
		registry.add(name, 5, notify);
	registry.add("CancelMibChangeNotify2", 1, [](ApiCall &call) { call.ret(call[0] == 0x6e746600 ? 0 : error_invalid_parameter); });
	registry.add("GetCurrentThreadCompartmentId", 0, [](ApiCall &call) { call.ret(1); });
	registry.add("SetCurrentThreadCompartmentId", 1, [](ApiCall &call) { call.ret(call.u32(0) <= 1 ? 0 : error_invalid_parameter); });
	registry.add("GetUniDirectionalAdapterInfo", 2, [](ApiCall &call) { call.ret(232); });
	// The network is the host's: a program changes it as little as one that is no administrator's does on Windows.
	struct Change {
		const char *name;
		uint32_t arguments;
	};
	for (const auto &change : {Change{"AddIPAddress", 5}, Change{"DeleteIPAddress", 1}, Change{"CreateIpForwardEntry", 1}, Change{"DeleteIpForwardEntry", 1},
			Change{"SetIpForwardEntry", 1}, Change{"CreateIpForwardEntry2", 1}, Change{"DeleteIpForwardEntry2", 1}, Change{"SetIpForwardEntry2", 1},
			Change{"CreateIpNetEntry", 1}, Change{"DeleteIpNetEntry", 1}, Change{"SetIpNetEntry", 1}, Change{"FlushIpNetTable", 1},
			Change{"CreateIpNetEntry2", 1}, Change{"DeleteIpNetEntry2", 1}, Change{"SetIpNetEntry2", 1}, Change{"FlushIpNetTable2", 2},
			Change{"CreateProxyArpEntry", 3}, Change{"DeleteProxyArpEntry", 3}, Change{"SetIfEntry", 1}, Change{"SetIpInterfaceEntry", 1},
			Change{"CreateUnicastIpAddressEntry", 1}, Change{"DeleteUnicastIpAddressEntry", 1}, Change{"SetUnicastIpAddressEntry", 1},
			Change{"IpReleaseAddress", 1}, Change{"IpRenewAddress", 1}, Change{"EnableRouter", 2}, Change{"UnenableRouter", 2}})
		registry.add(change.name, change.arguments, [](ApiCall &call) { call.ret(error_access_denied); });
}

}
