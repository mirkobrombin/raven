#include "interfaces.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ifaddrs.h>
#include <map>
#include <net/if.h>
#include <set>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

namespace raven {

std::vector<HostInterface> host_interfaces()
{
	std::vector<HostInterface> interfaces;
	ifaddrs *list = nullptr;
	if (::getifaddrs(&list))
		return interfaces;
	std::set<std::string> seen;
	for (const auto *entry = list; entry; entry = entry->ifa_next) {
		if (!entry->ifa_name || !seen.insert(entry->ifa_name).second)
			continue;
		HostInterface interface;
		interface.name = entry->ifa_name;
		interface.index = ::if_nametoindex(entry->ifa_name);
		interface.status = (entry->ifa_flags & IFF_UP) && (entry->ifa_flags & IFF_RUNNING) ? 1 : 2;
		interface.type = (entry->ifa_flags & IFF_LOOPBACK) ? if_type_loopback :
			::access(("/sys/class/net/" + interface.name + "/wireless").c_str(), F_OK) == 0 ? if_type_wireless : if_type_ethernet;
		if (const int probe = ::socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0); probe >= 0) {
			ifreq request{};
			std::strncpy(request.ifr_name, entry->ifa_name, IFNAMSIZ - 1);
			if (::ioctl(probe, SIOCGIFMTU, &request) == 0)
				interface.mtu = uint32_t(request.ifr_mtu);
			if (interface.type != if_type_loopback && ::ioctl(probe, SIOCGIFHWADDR, &request) == 0) {
				std::memcpy(interface.hardware, request.ifr_hwaddr.sa_data, 6);
				interface.hardware_length = 6;
			}
			::close(probe);
		}
		interfaces.push_back(std::move(interface));
	}
	::freeifaddrs(list);
	return interfaces;
}

std::vector<uint8_t> mib_if_row(const HostInterface &interface)
{
	std::vector<uint8_t> row(mib_if_row_size, 0);
	const auto put32 = [&](size_t at, uint32_t value) { std::memcpy(row.data() + at, &value, 4); };
	// \DEVICE\TCPIP_{index}: Windows names an interface by the GUID the driver gave it, and every interface here has an index it answers
	// to instead, so the name carries that and keeps the shape a program parses.
	char name[64];
	const int written = std::snprintf(name, sizeof name, "\\DEVICE\\TCPIP_{00000000-0000-0000-0000-%012u}", interface.index);
	const size_t name_length = std::min<size_t>(written > 0 ? size_t(written) : 0, 255);
	for (size_t at = 0; at < name_length; ++at)
		row[at * 2] = uint8_t(name[at]);
	put32(512, interface.index);
	put32(516, interface.type);
	put32(520, interface.mtu);
	// The link speed is the one a medium of this kind would have; nothing here measures it.
	put32(524, interface.type == if_type_loopback ? 10000000 : 1000000000);
	put32(528, interface.hardware_length);
	std::memcpy(row.data() + 532, interface.hardware, std::min<uint32_t>(interface.hardware_length, 8));
	// AdminStatus is enabled; OperStatus is operational (IF_OPER_STATUS_OPERATIONAL) only while the interface carries traffic, and
	// disconnected otherwise.
	put32(540, 1);
	put32(544, interface.status == 1 ? 5 : 2);
	const size_t description = std::min<size_t>(interface.name.size(), 255);
	put32(600, uint32_t(description));
	std::memcpy(row.data() + 604, interface.name.data(), description);
	return row;
}

std::vector<uint8_t> mib_if_row2(const HostInterface &interface)
{
	std::vector<uint8_t> row(mib_if_row2_size, 0);
	const auto put32 = [&](size_t at, uint32_t value) { std::memcpy(row.data() + at, &value, 4); };
	const auto put64 = [&](size_t at, uint64_t value) { std::memcpy(row.data() + at, &value, 8); };
	const bool loopback = interface.type == if_type_loopback;
	put64(0, interface_luid(interface.type, interface.index));
	put32(8, interface.index);
	// The GUID GetAdaptersAddresses names the adapter by, {00000000-0000-0000-0000-<index in 12 hex digits>}: the index in the last six
	// bytes, most significant first.
	for (size_t byte = 0; byte < 6; ++byte)
		row[22 + byte] = uint8_t(uint64_t(interface.index) >> (8 * (5 - byte)));
	// The alias and the description are the host's name for the interface.
	const size_t name = std::min<size_t>(interface.name.size(), 256);
	for (size_t at = 0; at < name; ++at) {
		row[28 + at * 2] = uint8_t(interface.name[at]);
		row[542 + at * 2] = uint8_t(interface.name[at]);
	}
	const uint32_t hardware = std::min<uint32_t>(interface.hardware_length, 8);
	put32(1056, hardware);
	std::memcpy(row.data() + 1060, interface.hardware, hardware);
	std::memcpy(row.data() + 1092, interface.hardware, hardware);
	put32(1124, interface.mtu);
	put32(1128, interface.type);
	// No tunnel; the medium is 802.3 or the loopback one (NdisMediumLoopback), the physical medium native 802.11 for a wireless card.
	put32(1136, loopback ? 11 : 0);
	put32(1140, interface.type == if_type_wireless ? 9 : loopback ? 0 : 14);
	// A loopback interface has loopback access, any other broadcast access; both send and receive.
	put32(1144, loopback ? 1 : 2);
	// A real card is a hardware interface with a connector.
	row[1152] = loopback ? 0 : 0x05;
	// The operational and the media state follow the interface: up and connected while it carries traffic. It is enabled, and a
	// dedicated connection.
	put32(1156, interface.status == 1 ? 1 : 2);
	put32(1160, 1);
	put32(1164, interface.status == 1 ? 1 : 2);
	put32(1184, 1);
	const uint64_t speed = loopback ? 10000000 : 1000000000;
	put64(1192, speed);
	put64(1200, speed);
	return row;
}

}
