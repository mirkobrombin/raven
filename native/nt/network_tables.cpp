#include "network_tables.h"
#include "guest_allocator.h"

#include <algorithm>
#include <arpa/inet.h>
#include <bit>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <ifaddrs.h>
#include <linux/neighbour.h>
#include <linux/rtnetlink.h>
#include <net/if.h>
#include <net/route.h>
#include <netinet/in.h>
#include <sstream>
#include <sys/socket.h>
#include <unistd.h>

namespace raven {

namespace {

// Linux socket states in /proc/net/tcp order and the MIB_TCP_STATE values Windows reports for them.
uint32_t windows_tcp_state(unsigned host)
{
	static constexpr uint32_t states[] = {0, 5, 3, 4, 6, 7, 11, 1, 8, 10, 2, 9};
	return host < std::size(states) ? states[host] : 1;
}

// The sockets of the processes this user runs, by inode.
std::map<uint64_t, uint32_t> socket_owners()
{
	std::map<uint64_t, uint32_t> owners;
	std::error_code error;
	for (const auto &process : std::filesystem::directory_iterator("/proc", error)) {
		const auto name = process.path().filename().string();
		if (name.empty() || !std::all_of(name.begin(), name.end(), [](char c) { return c >= '0' && c <= '9'; }))
			continue;
		std::error_code inner;
		for (const auto &descriptor : std::filesystem::directory_iterator(process.path() / "fd", inner)) {
			char target[64];
			const auto length = ::readlink(descriptor.path().c_str(), target, sizeof(target) - 1);
			if (length <= 8)
				continue;
			target[length] = 0;
			uint64_t inode = 0;
			if (std::sscanf(target, "socket:[%lu]", &inode) == 1)
				owners.emplace(inode, uint32_t(std::stoul(name)));
		}
	}
	return owners;
}

// An address as the kernel prints it in its socket tables, each 32-bit word of it in host order.
void read_words(const std::string &hex, NetworkAddress &address)
{
	for (size_t word = 0; word * 8 < hex.size() && word < 4; ++word) {
		const uint32_t value = uint32_t(std::stoul(hex.substr(word * 8, 8), nullptr, 16));
		std::memcpy(address.data() + word * 4, &value, 4);
	}
}

// An address as the kernel prints it in its IPv6 routes, byte by byte.
void read_bytes(const std::string &hex, NetworkAddress &address)
{
	for (size_t at = 0; at < address.size() && at * 2 + 2 <= hex.size(); ++at)
		address[at] = uint8_t(std::stoul(hex.substr(at * 2, 2), nullptr, 16));
}

void read_counters(const char *file, std::map<std::string, uint64_t> &counters)
{
	std::ifstream table(file);
	std::string names, values;
	// The IPv4 counters come as two lines for each protocol, first their names and then their values.
	while (std::getline(table, names) && std::getline(table, values)) {
		std::istringstream name_fields(names), value_fields(values);
		std::string protocol, name, value;
		name_fields >> protocol;
		value_fields >> value;
		if (protocol.empty() || protocol.back() != ':' || value != protocol)
			return;
		protocol.pop_back();
		// The largest number of connections is -1 when there is no limit.
		while (name_fields >> name && value_fields >> value)
			counters[protocol + name] = uint64_t(std::stoll(value));
	}
}

}

std::vector<HostEndpoint> host_endpoints(bool udp, bool v6)
{
	std::vector<HostEndpoint> entries;
	std::ifstream table(std::string("/proc/net/") + (udp ? "udp" : "tcp") + (v6 ? "6" : ""));
	std::string line;
	std::getline(table, line);
	std::map<uint64_t, uint32_t> owners;
	bool owners_read = false;
	while (std::getline(table, line)) {
		std::istringstream fields(line);
		std::string slot, local, remote, state, queues, timer, retransmits, uid, timeout, inode;
		if (!(fields >> slot >> local >> remote >> state >> queues >> timer >> retransmits >> uid >> timeout >> inode))
			continue;
		HostEndpoint entry;
		const auto address = [&](const std::string &text, NetworkAddress &out, uint32_t &port) {
			const auto colon = text.find(':');
			read_words(text.substr(0, colon), out);
			port = uint32_t(std::stoul(text.substr(colon + 1), nullptr, 16));
		};
		address(local, entry.local, entry.local_port);
		address(remote, entry.remote, entry.remote_port);
		entry.state = udp ? 0 : windows_tcp_state(unsigned(std::stoul(state, nullptr, 16)));
		if (const uint64_t node = std::stoull(inode)) {
			if (!owners_read) {
				owners = socket_owners();
				owners_read = true;
			}
			if (const auto found = owners.find(node); found != owners.end())
				entry.pid = found->second;
		}
		entries.push_back(entry);
	}
	return entries;
}

std::vector<HostAddress> host_addresses(uint32_t family)
{
	std::vector<HostAddress> result;
	ifaddrs *list = nullptr;
	if (::getifaddrs(&list))
		return result;
	for (const auto *entry = list; entry; entry = entry->ifa_next) {
		if (!entry->ifa_addr || !entry->ifa_netmask)
			continue;
		const bool v6 = entry->ifa_addr->sa_family == AF_INET6;
		if ((!v6 && entry->ifa_addr->sa_family != AF_INET) || (family && family != (v6 ? windows_inet6 : windows_inet)))
			continue;
		HostAddress address;
		address.family = v6 ? windows_inet6 : windows_inet;
		address.interface = ::if_nametoindex(entry->ifa_name);
		NetworkAddress mask{};
		if (v6) {
			const auto *full = reinterpret_cast<const sockaddr_in6 *>(entry->ifa_addr);
			std::memcpy(address.address.data(), &full->sin6_addr, 16);
			std::memcpy(mask.data(), &reinterpret_cast<const sockaddr_in6 *>(entry->ifa_netmask)->sin6_addr, 16);
			address.scope = full->sin6_scope_id;
		} else {
			std::memcpy(address.address.data(), &reinterpret_cast<const sockaddr_in *>(entry->ifa_addr)->sin_addr, 4);
			std::memcpy(mask.data(), &reinterpret_cast<const sockaddr_in *>(entry->ifa_netmask)->sin_addr, 4);
		}
		for (const auto byte : mask)
			address.prefix = uint8_t(address.prefix + std::popcount(byte));
		result.push_back(address);
	}
	::freeifaddrs(list);
	return result;
}

std::vector<HostRoute> host_routes(uint32_t family)
{
	std::vector<HostRoute> routes;
	std::string line, name;
	if (family != windows_inet6) {
		std::ifstream table("/proc/net/route");
		std::getline(table, line);
		while (std::getline(table, line)) {
			std::istringstream words(line);
			uint32_t destination, gateway, flags, references, uses, metric, mask;
			// The addresses are printed as the words they are in memory, in network order.
			if (!(words >> name >> std::hex >> destination >> gateway >> flags >> std::dec >> references >> uses >> metric >> std::hex >> mask) ||
				!(flags & RTF_UP))
				continue;
			HostRoute route;
			route.interface = ::if_nametoindex(name.c_str());
			route.metric = metric;
			std::memcpy(route.destination.data(), &destination, 4);
			std::memcpy(route.gateway.data(), &gateway, 4);
			route.prefix = uint8_t(std::popcount(mask));
			route.indirect = flags & RTF_GATEWAY;
			routes.push_back(route);
		}
		// The kernel keeps the loopback network in a table of its own, which Windows lists with the others.
		for (const auto &address : host_addresses(windows_inet))
			if (address.address[0] == 127) {
				HostRoute route;
				route.interface = address.interface;
				route.destination[0] = 127;
				route.prefix = address.prefix;
				route.gateway = address.address;
				route.loopback = true;
				routes.push_back(route);
			}
	}
	if (family != windows_inet) {
		std::ifstream table("/proc/net/ipv6_route");
		while (std::getline(table, line)) {
			std::istringstream words(line);
			std::string destination, source, gateway;
			uint32_t prefix, source_prefix, metric, references, uses, flags;
			if (!(words >> destination >> std::hex >> prefix >> source >> source_prefix >> gateway >> metric >> references >> uses >> flags >> name) ||
				!(flags & RTF_UP) || flags & RTF_REJECT)
				continue;
			HostRoute route;
			route.family = windows_inet6;
			route.interface = ::if_nametoindex(name.c_str());
			route.metric = metric;
			read_bytes(destination, route.destination);
			read_bytes(gateway, route.gateway);
			route.prefix = uint8_t(prefix);
			route.indirect = flags & RTF_GATEWAY;
			route.loopback = name == "lo";
			routes.push_back(route);
		}
	}
	return routes;
}

std::vector<HostNeighbour> host_neighbours(uint32_t family)
{
	std::vector<HostNeighbour> result;
	const int descriptor = ::socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_ROUTE);
	if (descriptor < 0)
		return result;
	struct {
		nlmsghdr header;
		ndmsg message;
	} request{};
	request.header.nlmsg_len = sizeof request;
	request.header.nlmsg_type = RTM_GETNEIGH;
	request.header.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
	request.message.ndm_family = family == windows_inet6 ? AF_INET6 : family ? AF_INET : AF_UNSPEC;
	bool more = ::send(descriptor, &request, sizeof request, 0) == ssize_t(sizeof request);
	alignas(nlmsghdr) uint8_t buffer[32768];
	while (more) {
		auto left = ::recv(descriptor, buffer, sizeof buffer, 0);
		if (left <= 0)
			break;
		for (const auto *header = reinterpret_cast<const nlmsghdr *>(buffer); NLMSG_OK(header, left); header = NLMSG_NEXT(header, left)) {
			if (header->nlmsg_type == NLMSG_DONE || header->nlmsg_type == NLMSG_ERROR) {
				more = false;
				break;
			}
			const auto *message = static_cast<const ndmsg *>(NLMSG_DATA(header));
			if (message->ndm_family != AF_INET && message->ndm_family != AF_INET6)
				continue;
			HostNeighbour neighbour;
			neighbour.family = message->ndm_family == AF_INET6 ? windows_inet6 : windows_inet;
			neighbour.interface = uint32_t(message->ndm_ifindex);
			neighbour.state = message->ndm_state;
			auto size = int(header->nlmsg_len - NLMSG_LENGTH(sizeof *message));
			for (const auto *part = reinterpret_cast<const rtattr *>(message + 1); RTA_OK(part, size); part = RTA_NEXT(part, size)) {
				const auto *bytes = static_cast<const uint8_t *>(RTA_DATA(part));
				const size_t length = RTA_PAYLOAD(part);
				if (part->rta_type == NDA_DST)
					std::memcpy(neighbour.address.data(), bytes, std::min(length, neighbour.address.size()));
				else if (part->rta_type == NDA_LLADDR)
					neighbour.hardware.assign(bytes, bytes + std::min<size_t>(length, 32));
			}
			// Addresses that need no neighbour, such as the loopback and multicast ones, are no entries of the table.
			if (!(neighbour.state & NUD_NOARP))
				result.push_back(std::move(neighbour));
		}
	}
	::close(descriptor);
	return result;
}

std::map<std::string, uint64_t> host_counters()
{
	std::map<std::string, uint64_t> counters;
	read_counters("/proc/net/snmp", counters);
	std::ifstream table("/proc/net/snmp6");
	std::string name;
	uint64_t value;
	while (table >> name >> value)
		counters[name] = value;
	return counters;
}

std::array<uint8_t, 28> socket_address(uint32_t family, const NetworkAddress &address, uint32_t port, uint32_t scope)
{
	std::array<uint8_t, 28> bytes{};
	bytes[0] = uint8_t(family);
	bytes[2] = uint8_t(port >> 8);
	bytes[3] = uint8_t(port);
	if (family == windows_inet6) {
		std::memcpy(bytes.data() + 8, address.data(), 16);
		std::memcpy(bytes.data() + 24, &scope, 4);
	} else {
		std::memcpy(bytes.data() + 4, address.data(), 4);
	}
	return bytes;
}

void give_mib_table(ApiCall &call, GuestAllocator &allocator, uint64_t output, const std::vector<std::vector<uint8_t>> &rows)
{
	std::vector<uint8_t> table(8, 0);
	const uint32_t count = uint32_t(rows.size());
	std::memcpy(table.data(), &count, 4);
	for (const auto &row : rows)
		table.insert(table.end(), row.begin(), row.end());
	const uint64_t block = allocator.allocate(table.size(), false);
	if (!block) {
		call.ret(8);
		return;
	}
	call.write(block, table);
	call.store_pointer(output, block);
	call.ret(0);
}

}
