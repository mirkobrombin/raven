#include "child_process.h"
#include "interfaces.h"
#include "kernel_context.h"
#include "sandbox.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <ifaddrs.h>
#include <map>
#include <mutex>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <linux/errqueue.h>
#include <sstream>
#include <sys/socket.h>
#include <unistd.h>

// The IPv4 side of iphlpapi that reads the host's own tables, and Winsock's older name lookups.

namespace raven {

namespace {

constexpr uint32_t error_invalid_parameter = 87, error_insufficient_buffer = 122, error_no_data = 232;

// Hands a table to the program: a count, then the rows; the size it needs and an error when the buffer is too small.
void give_table(ApiCall &call, const std::vector<std::vector<uint32_t>> &rows)
{
	if (!call[1]) {
		call.ret(error_invalid_parameter);
		return;
	}
	std::vector<uint32_t> words{uint32_t(rows.size())};
	for (const auto &row : rows)
		words.insert(words.end(), row.begin(), row.end());
	const uint32_t needed = uint32_t(words.size() * 4), capacity = call.load<uint32_t>(call[1]);
	call.store<uint32_t>(call[1], needed);
	if (!call[0] || capacity < needed) {
		call.ret(error_insufficient_buffer);
		return;
	}
	call.write(call[0], std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(words.data()), needed));
	call.ret(rows.empty() ? error_no_data : 0);
}

// MIB_IPADDRROW: the address, the interface, the mask, the broadcast bit, the reassembly size and MIB_IPADDR_PRIMARY in the upper half.
std::vector<std::vector<uint32_t>> address_rows()
{
	std::vector<std::vector<uint32_t>> rows;
	ifaddrs *list = nullptr;
	if (::getifaddrs(&list))
		return rows;
	for (const auto *entry = list; entry; entry = entry->ifa_next) {
		if (!entry->ifa_addr || entry->ifa_addr->sa_family != AF_INET || !entry->ifa_netmask)
			continue;
		rows.push_back({reinterpret_cast<const sockaddr_in *>(entry->ifa_addr)->sin_addr.s_addr, ::if_nametoindex(entry->ifa_name),
			reinterpret_cast<const sockaddr_in *>(entry->ifa_netmask)->sin_addr.s_addr, 1, 65535, 0x00010000});
	}
	::freeifaddrs(list);
	return rows;
}

// MIB_IPFORWARDROW, 14 words, of the kernel's main routing table: destination, mask, policy, next hop, interface, type (3 direct, 4
// indirect), protocol (3, set by management), age, next hop system and five metrics, of which only the first is known.
std::vector<std::vector<uint32_t>> route_rows()
{
	std::vector<std::vector<uint32_t>> rows;
	std::ifstream table("/proc/net/route");
	std::string line;
	std::getline(table, line);
	while (std::getline(table, line)) {
		std::istringstream words(line);
		std::string name;
		uint32_t destination, gateway, flags, references, uses, metric, mask;
		// The addresses are printed as the words they are in memory, in network order.
		if (!(words >> name >> std::hex >> destination >> gateway >> flags >> std::dec >> references >> uses >> metric >> std::hex >> mask) ||
			!(flags & 1))
			continue;
		const uint32_t none = ~uint32_t(0);
		rows.push_back({destination, mask, 0, gateway, ::if_nametoindex(name.c_str()), flags & 2 ? 4u : 3u, 3, 0, 0, metric, none, none, none, none});
	}
	return rows;
}

// MIB_IPNETROW, 6 words, of the kernel's neighbour table: interface, length and 8 bytes of the hardware address, address, and type (2
// invalid, 3 dynamic, 4 static).
std::vector<std::vector<uint32_t>> neighbour_rows()
{
	std::vector<std::vector<uint32_t>> rows;
	std::ifstream table("/proc/net/arp");
	std::string line;
	std::getline(table, line);
	while (std::getline(table, line)) {
		std::istringstream words(line);
		std::string address, kind, flags, hardware, mask, name;
		in_addr parsed{};
		unsigned bytes[6];
		if (!(words >> address >> kind >> flags >> hardware >> mask >> name) || ::inet_pton(AF_INET, address.c_str(), &parsed) != 1 ||
			std::sscanf(hardware.c_str(), "%x:%x:%x:%x:%x:%x", bytes, bytes + 1, bytes + 2, bytes + 3, bytes + 4, bytes + 5) != 6)
			continue;
		const uint32_t state = uint32_t(std::stoul(flags, nullptr, 16));
		rows.push_back({::if_nametoindex(name.c_str()), 6, bytes[0] | bytes[1] << 8 | bytes[2] << 16 | bytes[3] << 24, bytes[4] | bytes[5] << 8,
			parsed.s_addr, state & 4 ? 4u : state & 2 ? 3u : 2u});
	}
	return rows;
}

// An open ICMP handle: each echo opens a host socket of its own, so the handle carries nothing.
class EchoFile : public KernelObject {
public:
	std::u16string_view type_name() const override { return u"File"; }
};

struct EchoReply {
	uint32_t address = 0, status = 11010;  // IP_REQ_TIMED_OUT
	uint32_t elapsed = 0;
	uint8_t ttl = 0;
	std::vector<uint8_t> data;
};

// What the error the host queued on the socket says of the echo: the IP_STATUS code, and the router or host that sent it.
void read_echo_error(int descriptor, EchoReply &reply)
{
	uint8_t data[64], control[512];
	iovec part{data, sizeof data};
	msghdr message{};
	message.msg_iov = &part;
	message.msg_iovlen = 1;
	message.msg_control = control;
	message.msg_controllen = sizeof control;
	if (::recvmsg(descriptor, &message, MSG_ERRQUEUE | MSG_DONTWAIT) < 0)
		return;
	for (auto *header = CMSG_FIRSTHDR(&message); header; header = CMSG_NXTHDR(&message, header)) {
		if (header->cmsg_level != IPPROTO_IP || header->cmsg_type != IP_RECVERR)
			continue;
		sock_extended_err error;
		std::memcpy(&error, CMSG_DATA(header), sizeof error);
		// Destination unreachable (3) by its code, time exceeded (11) on the way or while put together again.
		if (error.ee_type == 11)
			reply.status = error.ee_code ? 11014 : 11013;
		else
			reply.status = error.ee_errno == EMSGSIZE ? 11009 : error.ee_code < 4 ? 11002 + error.ee_code : 11003;
		sockaddr_in offender;
		std::memcpy(&offender, CMSG_DATA(header) + sizeof error, sizeof offender);
		if (offender.sin_family == AF_INET)
			reply.address = offender.sin_addr.s_addr;
	}
}

// Reads the answer that waits on the socket; false for one to another echo.
bool read_echo_reply(int descriptor, EchoReply &reply)
{
	std::vector<uint8_t> packet(65536);
	uint8_t control[128];
	sockaddr_in from{};
	iovec part{packet.data(), packet.size()};
	msghdr message{};
	message.msg_name = &from;
	message.msg_namelen = sizeof from;
	message.msg_iov = &part;
	message.msg_iovlen = 1;
	message.msg_control = control;
	message.msg_controllen = sizeof control;
	const auto size = ::recvmsg(descriptor, &message, MSG_DONTWAIT);
	if (size < 8 || packet[0] != 0)
		return false;
	reply.address = from.sin_addr.s_addr;
	reply.status = 0;
	reply.data.assign(packet.begin() + 8, packet.begin() + size);
	for (auto *header = CMSG_FIRSTHDR(&message); header; header = CMSG_NXTHDR(&message, header))
		if (header->cmsg_level == IPPROTO_IP && header->cmsg_type == IP_TTL)
			reply.ttl = *CMSG_DATA(header);
	return true;
}

}

void register_network_api(ApiRegistry &registry, KernelContext &context)
{
	// The rows sorted by their first word, an address in network order, when the program asks for it.
	const auto sorted = [](std::vector<std::vector<uint32_t>> rows, bool sort) {
		if (sort)
			std::sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) { return ntohl(a[0]) < ntohl(b[0]); });
		return rows;
	};
	registry.add("GetIpAddrTable", 3, [sorted](ApiCall &call) { give_table(call, sorted(address_rows(), call.u32(2) != 0)); });
	registry.add("GetIpForwardTable", 3, [sorted](ApiCall &call) { give_table(call, sorted(route_rows(), call.u32(2) != 0)); });
	registry.add("GetIpNetTable", 3, [](ApiCall &call) {
		auto rows = neighbour_rows();
		if (call.u32(2))
			std::sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) { return ntohl(a[4]) < ntohl(b[4]); });
		give_table(call, rows);
	});
	// GetBestRoute(destination, source, row): the route with the longest mask that holds the destination, the lowest metric first.
	registry.add("GetBestRoute", 3, [](ApiCall &call) {
		if (!call[2]) {
			call.ret(error_invalid_parameter);
			return;
		}
		const auto rows = route_rows();
		const std::vector<uint32_t> *best = nullptr;
		for (const auto &row : rows)
			if ((call.u32(0) & row[1]) == row[0] && (!best || std::pair(ntohl(row[1]), ~row[9]) > std::pair(ntohl((*best)[1]), ~(*best)[9])))
				best = &row;
		if (!best) {
			call.ret(1232);  // ERROR_HOST_UNREACHABLE
			return;
		}
		call.write(call[2], std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(best->data()), best->size() * 4));
		call.ret(0);
	});
	// SendARP(destination, source, hardware address, its length): the address of the host's own interface or of a neighbour the kernel knows.
	registry.add("SendARP", 4, [](ApiCall &call) {
		if (!call[2] || !call[3] || call.load<uint32_t>(call[3]) < 6) {
			call.ret(error_invalid_parameter);
			return;
		}
		std::vector<uint8_t> found;
		for (const auto &row : address_rows())
			if (row[0] == call.u32(0))
				for (const auto &interface : host_interfaces())
					if (interface.index == row[1] && interface.hardware_length)
						found.assign(interface.hardware, interface.hardware + 6);
		for (const auto &row : neighbour_rows())
			if (found.empty() && row[4] == call.u32(0) && row[5] != 2)
				found.assign(reinterpret_cast<const uint8_t *>(&row[2]), reinterpret_cast<const uint8_t *>(&row[2]) + 6);
		if (found.empty()) {
			call.ret(67);  // ERROR_BAD_NET_NAME: nothing answers for the address
			return;
		}
		call.write(call[2], found);
		call.store<uint32_t>(call[3], 6);
		call.ret(0);
	});
	// GetInterfaceInfo(info, size): the count, then for each interface that is not the loopback its index and a 128-character name.
	registry.add("GetInterfaceInfo", 2, [](ApiCall &call) {
		std::vector<std::vector<uint32_t>> rows;
		for (const auto &interface : host_interfaces()) {
			if (interface.type == if_type_loopback)
				continue;
			std::vector<uint32_t> row(65, 0);
			row[0] = interface.index;
			// The name mib_if_row gives the interface, which both calls spell the same.
			std::memcpy(row.data() + 1, mib_if_row(interface).data(), 254);
			rows.push_back(std::move(row));
		}
		give_table(call, rows);
	});
	registry.add("GetFriendlyIfIndex", 1, [](ApiCall &call) { call.ret(call.u32(0)); });
	registry.add("if_nametoindex", 1, [](ApiCall &call) { call.ret(call[0] ? ::if_nametoindex(call.narrow(call[0], 256).c_str()) : 0); });
	registry.add("if_indextoname", 2, [](ApiCall &call) {
		char name[IF_NAMESIZE] = {};
		if (!call[1] || !::if_indextoname(call.u32(0), name)) {
			call.ret(0);
			return;
		}
		call.put_narrow(call[1], name, 256);
		call.ret(call[1]);
	});
	(void)context;
}

}
