#include "interfaces.h"
#include "kernel_context.h"
#include "network_tables.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cstring>
#include <initializer_list>
#include <tuple>

// The TCP and UDP endpoints of the host and the counters of its protocols, as iphlpapi lists them.

namespace raven {

namespace {

constexpr uint32_t error_not_supported = 50, error_invalid_parameter = 87, error_insufficient_buffer = 122;

enum class Owner { none, process, module };

// A row of an endpoint table, field by field.
struct EndpointRow {
	std::vector<uint8_t> bytes{};

	EndpointRow &number(uint32_t value)
	{
		const auto *first = reinterpret_cast<const uint8_t *>(&value);
		bytes.insert(bytes.end(), first, first + 4);
		return *this;
	}
	// The address, with a scope behind one of IPv6, and the port in network order.
	EndpointRow &place(bool v6, const NetworkAddress &address, uint32_t port)
	{
		bytes.insert(bytes.end(), address.begin(), address.begin() + (v6 ? 16 : 4));
		if (v6)
			number(0);
		return number(htons(uint16_t(port)));
	}
	EndpointRow &zeros(size_t count)
	{
		bytes.insert(bytes.end(), count, 0);
		return *this;
	}
	EndpointRow &align(size_t size)
	{
		return zeros((size - bytes.size() % size) % size);
	}
};

// MIB_TCPROW and MIB_TCP6ROW with what the kind of table adds: the process, or the process, a time and sixteen numbers of the module.
// The IPv6 rows with an owner have the state after the addresses.
EndpointRow tcp_row(const HostEndpoint &entry, bool v6, Owner owner, bool offload)
{
	EndpointRow row;
	const bool state_last = v6 && (owner != Owner::none || offload);
	if (!state_last)
		row.number(entry.state);
	row.place(v6, entry.local, entry.local_port).place(v6, entry.remote, entry.state == 2 ? 0 : entry.remote_port);
	if (state_last)
		row.number(entry.state);
	if (owner != Owner::none || offload)
		row.number(entry.pid);
	// MIB_TCPROW2 ends with whether the connection is offloaded to the network card (TcpConnectionOffloadStateInHost).
	if (offload)
		row.number(0);
	if (owner == Owner::module)
		row.align(8).zeros(8 + 16 * 8);
	return row;
}

EndpointRow udp_row(const HostEndpoint &entry, bool v6, Owner owner)
{
	EndpointRow row;
	row.place(v6, entry.local, entry.local_port);
	if (owner != Owner::none)
		row.number(entry.pid);
	if (owner == Owner::module)
		row.align(8).zeros(8 + 8 + 16 * 8);
	return row;
}

std::vector<HostEndpoint> endpoints(bool udp, bool v6, bool sorted)
{
	auto entries = host_endpoints(udp, v6);
	if (sorted)
		std::sort(entries.begin(), entries.end(), [](const HostEndpoint &a, const HostEndpoint &b) {
			return std::tie(a.local, a.local_port, a.remote, a.remote_port) < std::tie(b.local, b.local_port, b.remote, b.remote_port);
		});
	return entries;
}

std::vector<uint8_t> table_of(const std::vector<EndpointRow> &rows, bool wide)
{
	EndpointRow table;
	table.number(uint32_t(rows.size()));
	// The rows with a time start at a multiple of its size.
	if (wide)
		table.number(0);
	for (const auto &row : rows)
		table.bytes.insert(table.bytes.end(), row.bytes.begin(), row.bytes.end());
	return table.bytes;
}

// The table goes into the buffer when it fits; the size it needs is told either way.
void give(ApiCall &call, uint64_t buffer, uint64_t size, const std::vector<uint8_t> &table)
{
	if (!size) {
		call.ret(error_invalid_parameter);
		return;
	}
	const auto capacity = call.load<uint32_t>(size);
	call.store<uint32_t>(size, uint32_t(table.size()));
	if (!buffer || capacity < table.size()) {
		call.ret(error_insufficient_buffer);
		return;
	}
	call.write(buffer, table);
	call.ret(0);
}

}

void register_endpoint_api(ApiRegistry &registry, KernelContext &context)
{
	const auto tcp_table = [](bool v6, Owner owner, bool offload, bool sorted, bool listeners = true, bool connections = true) {
		std::vector<EndpointRow> rows;
		for (const auto &entry : endpoints(false, v6, sorted))
			if (entry.state == 2 ? listeners : connections)
				rows.push_back(tcp_row(entry, v6, owner, offload));
		return table_of(rows, owner == Owner::module);
	};
	const auto udp_table = [](bool v6, Owner owner, bool sorted) {
		std::vector<EndpointRow> rows;
		for (const auto &entry : endpoints(true, v6, sorted))
			rows.push_back(udp_row(entry, v6, owner));
		return table_of(rows, owner == Owner::module);
	};
	// GetExtendedTcpTable(table, size, sorted, family, class, reserved): the classes are three kinds of owner, each with the listeners, the
	// connections or all.
	registry.add("GetExtendedTcpTable", 6, [tcp_table](ApiCall &call) {
		const uint32_t family = call.u32(3), kind = call.u32(4);
		if (!call[1] || (family != windows_inet && family != windows_inet6) || kind > 8) {
			call.ret(error_invalid_parameter);
			return;
		}
		// The plain rows exist for IPv4 alone.
		if (family == windows_inet6 && kind < 3) {
			call.ret(error_not_supported);
			return;
		}
		const auto owner = kind < 3 ? Owner::none : kind < 6 ? Owner::process : Owner::module;
		give(call, call[0], call[1], tcp_table(family == windows_inet6, owner, false, call.u32(2) != 0, kind % 3 != 1, kind % 3 != 0));
	});
	registry.add("GetExtendedUdpTable", 6, [udp_table](ApiCall &call) {
		const uint32_t family = call.u32(3), kind = call.u32(4);
		if (!call[1] || (family != windows_inet && family != windows_inet6) || kind > 2) {
			call.ret(error_invalid_parameter);
			return;
		}
		give(call, call[0], call[1], udp_table(family == windows_inet6, kind == 0 ? Owner::none : kind == 1 ? Owner::process : Owner::module, call.u32(2) != 0));
	});
	for (const bool v6 : {false, true}) {
		registry.add(v6 ? "GetTcp6Table" : "GetTcpTable", 3, [=](ApiCall &call) { give(call, call[0], call[1], tcp_table(v6, Owner::none, false, call.u32(2) != 0)); });
		registry.add(v6 ? "GetTcp6Table2" : "GetTcpTable2", 3, [=](ApiCall &call) { give(call, call[0], call[1], tcp_table(v6, Owner::none, true, call.u32(2) != 0)); });
		registry.add(v6 ? "GetUdp6Table" : "GetUdpTable", 3, [=](ApiCall &call) { give(call, call[0], call[1], udp_table(v6, Owner::none, call.u32(2) != 0)); });
	}
	// The older forms give a table in a block of the heap named: (table, sorted, heap, flags), and the family last where it is asked for.
	const auto allocated = [&context](ApiCall &call, const std::vector<uint8_t> &table) {
		const auto block = context.allocator.allocate(table.size(), false);
		if (!block) {
			call.ret(8);
			return;
		}
		call.write(block, table);
		call.store_pointer(call[0], block);
		call.ret(0);
	};
	registry.add("AllocateAndGetTcpTableFromStack", 4, [=](ApiCall &call) { allocated(call, tcp_table(false, Owner::none, false, call.u32(1) != 0)); });
	registry.add("AllocateAndGetUdpTableFromStack", 4, [=](ApiCall &call) { allocated(call, udp_table(false, Owner::none, call.u32(1) != 0)); });
	registry.add("AllocateAndGetTcpExTableFromStack", 5, [=](ApiCall &call) {
		allocated(call, tcp_table(call.u32(4) == windows_inet6, Owner::process, false, call.u32(1) != 0));
	});
	registry.add("AllocateAndGetUdpExTableFromStack", 5, [=](ApiCall &call) {
		allocated(call, udp_table(call.u32(4) == windows_inet6, Owner::process, call.u32(1) != 0));
	});
	// Which service or component of the process owns an endpoint is not known, and closing one of another program is not allowed.
	for (const auto *name : {"GetOwnerModuleFromTcpEntry", "GetOwnerModuleFromTcp6Entry", "GetOwnerModuleFromUdpEntry", "GetOwnerModuleFromUdp6Entry"})
		registry.add(name, 4, [](ApiCall &call) { call.ret(1168); });
	registry.add("SetTcpEntry", 1, [](ApiCall &call) { call.ret(5); });
	// The detailed statistics of a connection are the administrator's to collect.
	for (const auto *name : {"GetPerTcpConnectionEStats", "GetPerTcp6ConnectionEStats"})
		registry.add(name, 11, [](ApiCall &call) { call.ret(5); });
	for (const auto *name : {"SetPerTcpConnectionEStats", "SetPerTcp6ConnectionEStats"})
		registry.add(name, 6, [](ApiCall &call) { call.ret(5); });

	// ---- counters ----
	const auto statistics = [](ApiCall &call, std::initializer_list<const char *> names, const std::string &protocol, std::initializer_list<uint32_t> last) {
		if (!call[0]) {
			call.ret(error_invalid_parameter);
			return;
		}
		const auto counters = host_counters();
		EndpointRow row;
		for (const auto *name : names) {
			const auto found = counters.find(protocol + name);
			row.number(found == counters.end() ? 0 : uint32_t(found->second));
		}
		for (const auto value : last)
			row.number(value);
		call.write(call[0], row.bytes);
		call.ret(0);
	};
	// The calls with a family take the one the plain calls lack.
	const auto add = [&registry](const std::string &name, const std::function<void(ApiCall &, bool)> &answer) {
		registry.add(name, 1, [=](ApiCall &call) { answer(call, false); });
		registry.add(name + "Ex", 2, [=](ApiCall &call) {
			if (call.u32(1) != windows_inet && call.u32(1) != windows_inet6)
				call.ret(error_invalid_parameter);
			else
				answer(call, call.u32(1) == windows_inet6);
		});
	};
	add("GetIpStatistics", [=](ApiCall &call, bool v6) {
		const uint32_t family = v6 ? windows_inet6 : windows_inet;
		statistics(call, {v6 ? "" : "Forwarding", v6 ? "" : "DefaultTTL", "InReceives", "InHdrErrors", "InAddrErrors", v6 ? "OutForwDatagrams" : "ForwDatagrams",
			"InUnknownProtos", "InDiscards", "InDelivers", "OutRequests", "", "OutDiscards", "OutNoRoutes", "ReasmTimeout", "ReasmReqds", "ReasmOKs",
			"ReasmFails", "FragOKs", "FragFails", "FragCreates"}, v6 ? "Ip6" : "Ip",
			{uint32_t(host_interfaces().size()), uint32_t(host_addresses(family).size()), uint32_t(host_routes(family).size())});
		// The host tells whether it forwards and how long packets live for IPv4 alone; it does not forward unless it was set up to.
		if (call[0] && v6) {
			call.store<uint32_t>(call[0], 2);
			call.store<uint32_t>(call[0] + 4, 64);
		}
	});
	add("GetTcpStatistics", [=](ApiCall &call, bool v6) {
		statistics(call, {"RtoAlgorithm", "RtoMin", "RtoMax", "MaxConn", "ActiveOpens", "PassiveOpens", "AttemptFails", "EstabResets", "CurrEstab", "InSegs",
			"OutSegs", "RetransSegs", "InErrs", "OutRsts"}, "Tcp", {uint32_t(host_endpoints(false, v6).size())});
	});
	add("GetUdpStatistics", [=](ApiCall &call, bool v6) {
		statistics(call, {"InDatagrams", "NoPorts", "InErrors", "OutDatagrams"}, v6 ? "Udp6" : "Udp", {uint32_t(host_endpoints(true, v6).size())});
	});
	registry.add("GetIcmpStatistics", 1, [=](ApiCall &call) {
		statistics(call, {"InMsgs", "InErrors", "InDestUnreachs", "InTimeExcds", "InParmProbs", "InSrcQuenchs", "InRedirects", "InEchos", "InEchoReps",
			"InTimestamps", "InTimestampReps", "InAddrMasks", "InAddrMaskReps", "OutMsgs", "OutErrors", "OutDestUnreachs", "OutTimeExcds", "OutParmProbs",
			"OutSrcQuenchs", "OutRedirects", "OutEchos", "OutEchoReps", "OutTimestamps", "OutTimestampReps", "OutAddrMasks", "OutAddrMaskReps"}, "Icmp", {});
	});
	// MIB_ICMP_EX: for each direction the messages, the errors and how many there were of each of the 256 types.
	registry.add("GetIcmpStatisticsEx", 2, [](ApiCall &call) {
		const bool v6 = call.u32(1) == windows_inet6;
		if (!call[0] || (!v6 && call.u32(1) != windows_inet)) {
			call.ret(error_invalid_parameter);
			return;
		}
		const auto counters = host_counters();
		const auto counter = [&](const std::string &name) {
			const auto found = counters.find(name);
			return found == counters.end() ? 0 : uint32_t(found->second);
		};
		EndpointRow row;
		for (const std::string direction : {"In", "Out"}) {
			row.number(counter((v6 ? "Icmp6" : "Icmp") + direction + "Msgs")).number(counter((v6 ? "Icmp6" : "Icmp") + direction + "Errors"));
			for (int type = 0; type < 256; ++type)
				row.number(counter((v6 ? "Icmp6" : "IcmpMsg") + direction + "Type" + std::to_string(type)));
		}
		call.write(call[0], row.bytes);
		call.ret(0);
	});
	registry.add("SetIpStatistics", 1, [](ApiCall &call) { call.ret(5); });
	registry.add("SetIpStatisticsEx", 2, [](ApiCall &call) { call.ret(5); });
	registry.add("SetIpTTL", 1, [](ApiCall &call) { call.ret(5); });
}

}
