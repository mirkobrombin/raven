#include "child_process.h"
#include "interfaces.h"
#include "kernel_context.h"
#include "sandbox.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <ifaddrs.h>
#include <map>
#include <mutex>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sstream>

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
	(void)context;
}

}
