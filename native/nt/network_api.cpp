#include "child_process.h"
#include "host_resolver.h"
#include "interfaces.h"
#include "kernel_context.h"
#include "sandbox.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <ifaddrs.h>
#include <map>
#include <net/if.h>
#include <memory>
#include <optional>
#include <netinet/in.h>
#include <linux/errqueue.h>
#include <poll.h>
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
	// The kernel keeps the loopback network in a table of its own, which Windows lists with the others.
	for (const auto &row : address_rows())
		if ((ntohl(row[0]) >> 24) == 127)
			rows.push_back({row[0] & row[2], row[2], 0, row[0], row[1], 3, 2, 0, 0, 0, ~uint32_t(0), ~uint32_t(0), ~uint32_t(0), ~uint32_t(0)});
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

// What ParseNetworkString read: a name, or an address of either family, with a port, or with the length of a network's prefix.
struct NetworkString {
	uint32_t format = 0;
	std::u16string name;
	std::vector<uint8_t> address;
	uint32_t scope = 0;
	uint16_t port = 0;
	uint8_t prefix = 255;
};

std::u16string to_wide(std::string_view text) { return {text.begin(), text.end()}; }

std::optional<uint32_t> decimal(std::string_view text, uint32_t most)
{
	uint32_t value = 0;
	if (text.empty() || text.size() > 5 || text.find_first_not_of("0123456789") != text.npos)
		return std::nullopt;
	for (const char digit : text)
		value = value * 10 + uint32_t(digit - '0');
	return value <= most ? std::optional(value) : std::nullopt;
}

// The kinds asked for are bits, tried from the most particular: addresses, addresses with ports, networks, then names of hosts.
std::optional<NetworkString> network_string(const std::u16string &wide, uint32_t kinds)
{
	constexpr uint32_t v4_address = 0x1, v4_service = 0x2, v4_network = 0x4, v6_address = 0x8, v6_plain = 0x10, v6_service = 0x20,
		v6_plain_service = 0x40, v6_network = 0x80, host_name = 0x100, host_service = 0x200;
	std::string text;
	for (const char16_t unit : wide) {
		if (unit <= u' ' || unit >= 0x7f)
			return std::nullopt;
		text += char(unit);
	}
	const auto address_of = [](int family, const std::string &part) {
		std::vector<uint8_t> address(family == AF_INET ? 4 : 16);
		return ::inet_pton(family, part.c_str(), address.data()) == 1 ? address : std::vector<uint8_t>();
	};
	NetworkString found;
	const auto slash = text.find('/');
	if (slash != text.npos) {
		for (const int family : {AF_INET, AF_INET6}) {
			if (!(kinds & (family == AF_INET ? v4_network : v6_network)))
				continue;
			const auto address = address_of(family, text.substr(0, slash));
			const auto length = decimal(std::string_view(text).substr(slash + 1), uint32_t(address.size() * 8));
			if (address.empty() || !length)
				continue;
			// A network has nothing past its prefix.
			bool clean = true;
			for (uint32_t bit = *length; bit < address.size() * 8; ++bit)
				clean = clean && !(address[bit / 8] & (0x80 >> bit % 8));
			if (!clean)
				continue;
			found.format = family == AF_INET ? 2 : 3;
			found.address = address;
			found.prefix = uint8_t(*length);
			return found;
		}
		return std::nullopt;
	}
	// The address of the newer family, which may name an interface after a percent sign.
	const auto newer = [&](std::string part, bool scoped) {
		const auto percent = part.find('%');
		std::optional<uint32_t> scope = 0;
		if (percent != part.npos) {
			scope = scoped ? decimal(std::string_view(part).substr(percent + 1), 99999) : std::nullopt;
			part.resize(percent);
		}
		found.address = address_of(AF_INET6, part);
		found.scope = scope.value_or(0);
		found.format = 3;
		return scope && !found.address.empty();
	};
	if ((kinds & v4_address) && !(found.address = address_of(AF_INET, text)).empty()) {
		found.format = 2;
		return found;
	}
	if ((kinds & (v6_address | v6_plain)) && newer(text, kinds & v6_address))
		return found;
	const auto colon = text.rfind(':');
	const auto port = colon == text.npos ? std::nullopt : decimal(std::string_view(text).substr(colon + 1), 65535);
	const auto host = text.substr(0, colon);
	if (port && *port) {
		found.port = uint16_t(*port);
		if ((kinds & v4_service) && !(found.address = address_of(AF_INET, host)).empty()) {
			found.format = 2;
			return found;
		}
		if ((kinds & (v6_service | v6_plain_service)) && host.size() > 2 && host.front() == '[' && host.back() == ']' &&
			newer(host.substr(1, host.size() - 2), kinds & v6_service))
			return found;
	}
	const auto named = [](std::string_view name) {
		if (name.empty() || name.size() > 255)
			return false;
		size_t label = 0;
		for (size_t index = 0; index < name.size(); ++index) {
			const char letter = name[index];
			if (letter == '.') {
				if (!label)
					return false;
				label = 0;
			} else if (std::isalnum(static_cast<unsigned char>(letter)) || letter == '-' || letter == '_') {
				if (++label > 63)
					return false;
			} else
				return false;
		}
		return true;
	};
	found = NetworkString{};
	found.format = 1;
	if ((kinds & host_name) && named(text)) {
		found.name = to_wide(text);
		return found;
	}
	if ((kinds & host_service) && port && *port && named(host)) {
		found.name = to_wide(host);
		found.port = uint16_t(*port);
		return found;
	}
	return std::nullopt;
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
	// AllocateAndGetIpAddrTableFromStack(table out, sorted, heap, flags): the same table in memory of the program's heap.
	registry.add("AllocateAndGetIpAddrTableFromStack", 4, [sorted, &context](ApiCall &call) {
		const auto rows = sorted(address_rows(), call.u32(1) != 0);
		std::vector<uint32_t> words{uint32_t(rows.size())};
		for (const auto &row : rows)
			words.insert(words.end(), row.begin(), row.end());
		const auto block = call[0] ? context.allocator.allocate(words.size() * 4, false) : 0;
		if (!block) {
			call.ret(call[0] ? 8 : error_invalid_parameter);
			return;
		}
		call.write(block, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(words.data()), words.size() * 4));
		call.store_pointer(call[0], block);
		call.ret(0);
	});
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
	registry.add("IcmpCreateFile", 0, [&context](ApiCall &call) {
		const auto made = context.objects.add_object(std::make_shared<EchoFile>());
		if (made.status)
			call.fail(8, UINT64_MAX);
		else
			call.ret(made.value);
	});
	registry.add("IcmpCloseHandle", 1, [&context](ApiCall &call) {
		if (!context.objects.object_as<EchoFile>(call[0])) {
			call.fail(6);
			return;
		}
		context.objects.close(call[0]);
		call.ret(1);
	});
	// Sends one echo from the arguments after the destination (data, its size, options, reply buffer, its size, time-out) and writes the
	// ICMP_ECHO_REPLY; other threads run while it waits. Gives the number of replies, or zero with the reason as the last error.
	const auto echo = [&context](ApiCall &call, uint32_t destination, size_t at) {
		const size_t width = call.pointer_width(), record = width == 4 ? 28 : 40, size = uint16_t(call[at + 1]), room = call.u32(at + 4);
		if (!context.objects.object_as<EchoFile>(call[0]))
			return call.fail(6);
		if (!call[at + 3] || room < record + size)
			return call.fail(call[at + 3] ? 11001 : error_invalid_parameter);  // IP_BUF_TOO_SMALL
		if (!sandbox().network() && (ntohl(destination) >> 24) != 127)
			return call.fail(1231);  // ERROR_NETWORK_UNREACHABLE
		const int descriptor = ::socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, IPPROTO_ICMP);
		if (descriptor < 0)
			return call.fail(5);
		const std::unique_ptr<const int, void (*)(const int *)> closer(&descriptor, [](const int *open) { ::close(*open); });
		const int on = 1, ttl = call[at + 2] ? call.load<uint8_t>(call[at + 2]) : 128;
		const int fragment = call[at + 2] && (call.load<uint8_t>(call[at + 2] + 2) & 2) ? IP_PMTUDISC_DO : IP_PMTUDISC_DONT;
		::setsockopt(descriptor, IPPROTO_IP, IP_RECVERR, &on, sizeof on);
		::setsockopt(descriptor, IPPROTO_IP, IP_RECVTTL, &on, sizeof on);
		::setsockopt(descriptor, IPPROTO_IP, IP_MTU_DISCOVER, &fragment, sizeof fragment);
		if (ttl)
			::setsockopt(descriptor, IPPROTO_IP, IP_TTL, &ttl, sizeof ttl);
		// An echo request; the kernel fills in the identifier and the checksum.
		std::vector<uint8_t> packet{8, 0, 0, 0, 0, 0, 0, 1};
		if (size) {
			const auto data = call.read(call[at], size);
			packet.insert(packet.end(), data.begin(), data.end());
		}
		sockaddr_in target{};
		target.sin_family = AF_INET;
		target.sin_addr.s_addr = destination;
		EchoReply reply;
		const auto begin = std::chrono::steady_clock::now(), end = begin + std::chrono::milliseconds(call.u32(at + 5));
		if (::sendto(descriptor, packet.data(), packet.size(), 0, reinterpret_cast<const sockaddr *>(&target), sizeof target) < 0)
			reply.status = errno == EMSGSIZE ? 11009 : errno == EHOSTUNREACH ? 11003 : 11002;
		while (reply.status == 11010) {
			HostWait waiting;
			if (!context.threads.wait_descriptor(descriptor, POLLIN, end))
				break;
			if (!read_echo_reply(descriptor, reply))
				read_echo_error(descriptor, reply);
		}
		if (!reply.address && reply.status == 11010)
			return call.fail(11010);
		if (!reply.address)
			reply.address = destination;
		reply.elapsed = uint32_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - begin).count());
		reply.data.resize(std::min(reply.data.size(), room - record));
		std::vector<uint8_t> bytes(record, 0);
		const auto put = [&](size_t offset, uint32_t value) { std::memcpy(bytes.data() + offset, &value, 4); };
		put(0, reply.address);
		put(4, reply.status);
		put(8, reply.elapsed);
		put(12, uint32_t(reply.data.size()));
		bytes[16 + width] = reply.ttl;
		bytes.insert(bytes.end(), reply.data.begin(), reply.data.end());
		call.write(call[at + 3], bytes);
		call.store_pointer(call[at + 3] + 16, call[at + 3] + record);
		call.ret(1);
	};
	registry.add("IcmpSendEcho", 8, [echo](ApiCall &call) { echo(call, call.u32(1), 2); });
	// IcmpSendEcho2 and IcmpSendEcho2Ex put an event, a routine and its context, and the second a source address, before the destination.
	// The echo is over when the call returns; one that is to end later sets the event or queues the routine, and says it is pending.
	auto status_block = std::make_shared<uint64_t>(0);
	const auto echo_later = [&context, echo, status_block](ApiCall &call, size_t destination) {
		echo(call, call.u32(destination), destination + 1);
		const auto replies = call.result;
		if (!call[1] && !call[2])
			return;
		if (!replies && call.last_error() < 11000)
			return;
		if (!replies) {
			// The reply buffer carries the reason, as nothing else reaches the program.
			call.store<uint32_t>(call[destination + 4], call.u32(destination));
			call.store<uint32_t>(call[destination + 4] + 4, call.last_error());
		}
		if (!*status_block)
			*status_block = context.allocator.allocate(16, true);
		if (call[2])
			context.threads.queue_apc(context.threads.current(), {call[2], 0, {call[3], *status_block, 0}});
		else
			context.objects.set_event(call[1], true);
		call.fail(997);
	};
	registry.add("IcmpSendEcho2", 11, [echo_later](ApiCall &call) { echo_later(call, 4); });
	registry.add("IcmpSendEcho2Ex", 12, [echo_later](ApiCall &call) { echo_later(call, 5); });
	// Icmp6SendEcho2(handle, event, routine, context, source, destination, data, size, options, reply, its size, time-out). The reply is an
	// ICMPV6_ECHO_REPLY: the port, flow, address and scope of who answered, a status and the time, then the data.
	const auto echo6 = [&context](ApiCall &call) {
		constexpr size_t record = 36, status_at = 28, time_at = 32;
		constexpr uint32_t address_family = 23, buffer_too_small = 11001, timed_out = 11010, unreachable = 11003, failure = 11050;
		constexpr uint8_t request = 128, answer = 129;
		const size_t size = uint16_t(call[7]), room = call.u32(10);
		if (!context.objects.object_as<EchoFile>(call[0]))
			return call.fail(6);
		if (!call[5] || !call[9] || call.load<uint16_t>(call[5]) != address_family)
			return call.fail(error_invalid_parameter);
		if (room < record + size)
			return call.fail(buffer_too_small);
		// The two address structures differ only in the number of their family.
		const auto given = call.read(call[5], sizeof(sockaddr_in6));
		sockaddr_in6 target{};
		std::memcpy(&target, given.data(), sizeof target);
		target.sin6_family = AF_INET6;
		target.sin6_port = 0;
		if (!sandbox().network() && !IN6_IS_ADDR_LOOPBACK(&target.sin6_addr))
			return call.fail(1231);  // ERROR_NETWORK_UNREACHABLE
		const int descriptor = ::socket(AF_INET6, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, IPPROTO_ICMPV6);
		if (descriptor < 0)
			return call.fail(5);
		const std::unique_ptr<const int, void (*)(const int *)> closer(&descriptor, [](const int *open) { ::close(*open); });
		const int hops = call[8] ? call.load<uint8_t>(call[8]) : 128;
		if (hops)
			::setsockopt(descriptor, IPPROTO_IPV6, IPV6_UNICAST_HOPS, &hops, sizeof hops);
		std::vector<uint8_t> packet{request, 0, 0, 0, 0, 0, 0, 1};
		if (size) {
			const auto data = call.read(call[6], size);
			packet.insert(packet.end(), data.begin(), data.end());
		}
		uint32_t status = timed_out;
		std::vector<uint8_t> data;
		const auto begin = std::chrono::steady_clock::now(), end = begin + std::chrono::milliseconds(call.u32(11));
		if (::sendto(descriptor, packet.data(), packet.size(), 0, reinterpret_cast<const sockaddr *>(&target), sizeof target) < 0)
			status = errno == EHOSTUNREACH || errno == ENETUNREACH ? unreachable : failure;
		while (status == timed_out) {
			HostWait waiting;
			if (!context.threads.wait_descriptor(descriptor, POLLIN, end))
				break;
			std::vector<uint8_t> received(65536);
			socklen_t length = sizeof target;
			const auto count = ::recvfrom(descriptor, received.data(), received.size(), MSG_DONTWAIT, reinterpret_cast<sockaddr *>(&target), &length);
			if (count >= 8 && received[0] == answer) {
				status = 0;
				data.assign(received.begin() + 8, received.begin() + count);
			} else if (count < 0 && errno != EAGAIN) {
				status = unreachable;
			}
		}
		if (status)
			return call.fail(status);
		data.resize(std::min(data.size(), room - record));
		const uint32_t elapsed = uint32_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - begin).count());
		std::vector<uint8_t> bytes(record, 0);
		std::memcpy(bytes.data() + 6, &target.sin6_addr, 16);
		std::memcpy(bytes.data() + 22, &target.sin6_scope_id, 4);
		std::memcpy(bytes.data() + status_at, &status, 4);
		std::memcpy(bytes.data() + time_at, &elapsed, 4);
		bytes.insert(bytes.end(), data.begin(), data.end());
		call.write(call[9], bytes);
		call.ret(1);
	};
	registry.add("Icmp6CreateFile", 0, [&registry](ApiCall &call) { registry.handler("IcmpCreateFile")(call); });
	registry.add("Icmp6SendEcho2", 12, [&context, echo6, status_block](ApiCall &call) {
		constexpr uint32_t first_echo_error = 11000, status_at = 28, error_io_pending = 997;
		echo6(call);
		const auto replies = call.result;
		if ((!call[1] && !call[2]) || (!replies && call.last_error() < first_echo_error))
			return;
		if (!replies)
			call.store<uint32_t>(call[9] + status_at, call.last_error());
		if (!*status_block)
			*status_block = context.allocator.allocate(16, true);
		if (call[2])
			context.threads.queue_apc(context.threads.current(), {call[2], 0, {call[3], *status_block, 0}});
		else
			context.objects.set_event(call[1], true);
		call.fail(error_io_pending);
	});
	registry.add("Icmp6ParseReplies", 2, [](ApiCall &call) {
		constexpr uint32_t record = 36, status_at = 28;
		if (!call[0] || call.u32(1) < record) {
			call.fail(error_invalid_parameter);
			return;
		}
		if (const auto status = call.load<uint32_t>(call[0] + status_at))
			call.fail(status);
		else
			call.ret(1);
	});
	registry.add("IcmpParseReplies", 2, [](ApiCall &call) {
		if (!call[0] || call.u32(1) < 28) {
			call.fail(error_invalid_parameter);
			return;
		}
		const auto status = call.load<uint32_t>(call[0] + 4);
		if (status == 11010)
			call.fail(status);
		else
			call.ret(1);
	});
	// gethostbyname and gethostbyaddr answer with one HOSTENT for each thread, which its next lookup writes over, as Winsock's.
	auto host_blocks = std::make_shared<std::map<uint32_t, uint64_t>>();
	const auto give_host = [&context, host_blocks](ApiCall &call, const std::string &name, const std::vector<uint32_t> &addresses) {
		auto &block = (*host_blocks)[context.threads.current().id];
		if (!block)
			block = context.allocator.allocate(1024, true);
		// The record, the empty list of aliases, the list of addresses, the addresses, then the name.
		const size_t width = call.pointer_width(), count = std::min<size_t>(addresses.size(), 32);
		const uint64_t aliases = block + 4 * width, list = aliases + width, values = list + 33 * width, text = values + 32 * 4;
		call.store_pointer(block, text);
		call.store_pointer(block + width, aliases);
		call.store<uint16_t>(block + 2 * width, AF_INET);
		call.store<uint16_t>(block + 2 * width + 2, 4);
		call.store_pointer(block + 2 * width + (width == 4 ? 4 : 8), list);
		call.store_pointer(aliases, 0);
		for (size_t i = 0; i < count; ++i) {
			call.store<uint32_t>(values + i * 4, addresses[i]);
			call.store_pointer(list + i * width, values + i * 4);
		}
		call.store_pointer(list + count * width, 0);
		call.put_narrow(text, name.substr(0, 255), 256);
		call.ret(block);
	};
	registry.add("ParseNetworkString", 5, [](ApiCall &call) {
		if (!call[0]) {
			call.ret(87);
			return;
		}
		const auto found = network_string(call.wide(call[0], 512), call.u32(1));
		if (!found) {
			call.ret(87);
			return;
		}
		// NET_ADDRESS_INFO: which of the forms it is, then a name with its port in letters, or a socket address.
		if (call[2]) {
			call.store<uint32_t>(call[2], found->format);
			const uint64_t at = call[2] + 4;
			if (found->format == 1) {
				call.put_wide(at, found->name, 256);
				call.put_wide(at + 512, found->port ? to_wide(std::to_string(found->port)) : std::u16string(), 6);
			} else {
				std::vector<uint8_t> address(found->format == 2 ? 16 : 28);
				address[0] = found->format == 2 ? 2 : 23;
				address[2] = uint8_t(found->port >> 8);
				address[3] = uint8_t(found->port);
				std::copy(found->address.begin(), found->address.end(), address.begin() + (found->format == 2 ? 4 : 8));
				std::memcpy(address.data() + address.size() - 4, &found->scope, found->format == 3 ? 4 : 0);
				call.write(at, address);
			}
		}
		if (call[3])
			call.store<uint16_t>(call[3], found->port);
		if (call[4])
			call.store<uint8_t>(call[4], found->prefix);
		call.ret(0);
	});
	registry.add("gethostbyname", 1, [give_host](ApiCall &call) {
		const auto host = resolve_host(call[0] ? call.narrow(call[0], 1025) : std::string());
		if (host.error)
			call.fail(host.error);
		else
			give_host(call, host.name, host.addresses);
	});
	registry.add("gethostbyaddr", 3, [give_host](ApiCall &call) {
		if (call.i32(2) != AF_INET || !call[0] || call.i32(1) != 4) {
			call.fail(call.i32(2) != AF_INET ? 10047 : 10014);  // WSAEAFNOSUPPORT, WSAEFAULT
			return;
		}
		const auto host = resolve_address(call.load<uint32_t>(call[0]));
		if (host.error)
			call.fail(host.error);
		else
			give_host(call, host.name, host.addresses);
	});
}

}
