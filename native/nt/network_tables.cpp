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
