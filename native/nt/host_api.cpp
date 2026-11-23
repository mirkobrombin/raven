#include "access_token.h"
#include "actctx.h"
#include "interfaces.h"
#include "kernel_context.h"
#include "text.h"

#include <algorithm>
#include <array>
#include <arpa/inet.h>
#include <cstring>
#include <ctime>
#include <fstream>
#include <ifaddrs.h>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

namespace raven {

namespace {

constexpr uint32_t error_buffer_overflow = 111, error_insufficient_buffer = 122, error_no_data = 232, error_invalid_parameter = 87, wsaservice_not_found = 10108, wsa_invalid_handle = 6, wsa_not_enough_memory = 8, error_io_pending = 997, error_not_supported = 50, error_more_data = 234, error_no_more_items = 259;
constexpr uint32_t skip_unicast = 1, skip_anycast = 2, skip_multicast = 4, skip_dns_server = 8;
constexpr uint32_t windows_inet6 = 23;

// A set of device interfaces that SetupDi hands out; the host exposes no devices to the guest, so the set stays empty.
class DeviceInfoSet : public KernelObject {};

// An event log query: the log holds no records, so the query only ever reports that nothing more is there.
class EventQuery : public KernelObject {};
// An open color profile: the bytes of the ICC profile, read whole from memory or from a file.
class ColorProfile : public KernelObject {
public:
	std::vector<uint8_t> data;
};

struct Address {
	std::vector<uint8_t> socket_address;
	uint8_t prefix = 0;
};

struct Adapter : HostInterface {
	std::vector<Address> unicast;
};

// A SOCKADDR_IN or SOCKADDR_IN6 in Windows layout, without a port.
std::vector<uint8_t> windows_address(const sockaddr *host)
{
	std::vector<uint8_t> bytes;
	if (host->sa_family == AF_INET) {
		bytes.assign(16, 0);
		const uint16_t family = AF_INET;
		std::memcpy(bytes.data(), &family, 2);
		std::memcpy(bytes.data() + 4, &reinterpret_cast<const sockaddr_in *>(host)->sin_addr, 4);
	} else {
		const auto *source = reinterpret_cast<const sockaddr_in6 *>(host);
		bytes.assign(28, 0);
		const uint16_t family = uint16_t(windows_inet6);
		std::memcpy(bytes.data(), &family, 2);
		std::memcpy(bytes.data() + 8, &source->sin6_addr, 16);
		std::memcpy(bytes.data() + 24, &source->sin6_scope_id, 4);
	}
	return bytes;
}

uint8_t prefix_length(const sockaddr *mask)
{
	if (!mask)
		return 0;
	const uint8_t *bytes = mask->sa_family == AF_INET ? reinterpret_cast<const uint8_t *>(&reinterpret_cast<const sockaddr_in *>(mask)->sin_addr)
		: reinterpret_cast<const uint8_t *>(&reinterpret_cast<const sockaddr_in6 *>(mask)->sin6_addr);
	const size_t size = mask->sa_family == AF_INET ? 4 : 16;
	uint8_t bits = 0;
	for (size_t index = 0; index < size; ++index)
		bits = uint8_t(bits + __builtin_popcount(bytes[index]));
	return bits;
}

// The host's DNS servers, the nameserver lines of its resolver configuration, as Windows socket addresses (AF_INET6 is 23 there).
std::vector<std::vector<uint8_t>> host_dns_servers()
{
	std::vector<std::vector<uint8_t>> servers;
	std::ifstream configuration("/etc/resolv.conf");
	for (std::string line; std::getline(configuration, line);) {
		std::istringstream words(line);
		std::string keyword, address;
		if (!(words >> keyword >> address) || keyword != "nameserver")
			continue;
		address = address.substr(0, address.find('%'));
		in_addr four{};
		in6_addr six{};
		if (::inet_pton(AF_INET, address.c_str(), &four) == 1) {
			std::vector<uint8_t> bytes(16, 0);
			bytes[0] = AF_INET;
			std::memcpy(bytes.data() + 4, &four, 4);
			servers.push_back(std::move(bytes));
		} else if (::inet_pton(AF_INET6, address.c_str(), &six) == 1) {
			std::vector<uint8_t> bytes(28, 0);
			bytes[0] = 23;
			std::memcpy(bytes.data() + 8, &six, 16);
			servers.push_back(std::move(bytes));
		}
	}
	return servers;
}

std::vector<Adapter> host_adapters(uint32_t family)
{
	std::vector<Adapter> adapters;
	std::map<std::string, size_t> found;
	for (const auto &interface : host_interfaces()) {
		Adapter adapter;
		static_cast<HostInterface &>(adapter) = interface;
		found.emplace(interface.name, adapters.size());
		adapters.push_back(std::move(adapter));
	}
	ifaddrs *list = nullptr;
	if (::getifaddrs(&list))
		return adapters;
	for (const auto *entry = list; entry; entry = entry->ifa_next) {
		const auto position = entry->ifa_name ? found.find(entry->ifa_name) : found.end();
		if (position == found.end() || !entry->ifa_addr)
			continue;
		if (entry->ifa_addr->sa_family != AF_INET && entry->ifa_addr->sa_family != AF_INET6)
			continue;
		if (family && family != uint32_t(entry->ifa_addr->sa_family == AF_INET ? AF_INET : windows_inet6))
			continue;
		adapters[position->second].unicast.push_back({windows_address(entry->ifa_addr), prefix_length(entry->ifa_netmask)});
	}
	::freeifaddrs(list);
	// A family filter keeps only the adapters that have an address of that family.
	if (family)
		adapters.erase(std::remove_if(adapters.begin(), adapters.end(), [](const Adapter &adapter) { return adapter.unicast.empty(); }), adapters.end());
	return adapters;
}

struct GeoRegion {
	std::u16string_view two, three, number, name, currency, symbol;
};
#define GEO_REGION(two, three, number, name, currency, symbol) GeoRegion{u##two, u##three, u##number, u##name, u##currency, u##symbol},
constexpr GeoRegion geo_regions[] = {
#include "geo_regions.inc"
};
#undef GEO_REGION

// A region by its two-letter code, in either case, or by its three-digit number, as GetGeoInfoEx names one.
const GeoRegion *geo_region(std::u16string_view location)
{
	for (const auto &region : geo_regions) {
		if (location == region.number)
			return &region;
		if (location.size() == 2 && std::equal(location.begin(), location.end(), region.two.begin(),
				[](char16_t a, char16_t b) { return (a >= u'a' && a <= u'z' ? char16_t(a - 32) : a) == b; }))
			return &region;
	}
	return nullptr;
}

}

// The adapter list is built from the host interfaces. The records follow the IP_ADAPTER_ADDRESSES layout of the caller's pointer width.
void register_host_api(ApiRegistry &registry, KernelContext &context)
{
	auto &objects = context.objects;
	registry.add("GetAdaptersAddresses", 5, [](ApiCall &call) {
		const uint32_t family = call.u32(0), flags = call.u32(1);
		if (!call[4] || (family != 0 && family != AF_INET && family != windows_inet6)) {
			call.ret(error_invalid_parameter);
			return;
		}
		const size_t width = call.pointer_width();
		const auto adapters = host_adapters(family);
		if (adapters.empty()) {
			call.ret(error_no_data);
			return;
		}
		// Offsets in IP_ADAPTER_ADDRESSES_LH: the pointer fields follow the 64-bit alignment of the speeds and the 8-byte LUID.
		const auto align = [](size_t value, size_t boundary) { return (value + boundary - 1) & ~(boundary - 1); };
		size_t cursor = 8;
		const size_t next_at = cursor; cursor += width;
		const size_t name_at = cursor; cursor += width;
		const size_t unicast_at = cursor; cursor += width;
		cursor += 2 * width;
		const size_t dns_at = cursor; cursor += width;
		const size_t suffix_at = cursor; cursor += width;
		const size_t description_at = cursor; cursor += width;
		const size_t friendly_at = cursor; cursor += width;
		const size_t physical_at = cursor; cursor += 8;
		const size_t physical_length_at = cursor; cursor += 4;
		const size_t flags_at = cursor; cursor += 4;
		const size_t mtu_at = cursor; cursor += 4;
		const size_t type_at = cursor; cursor += 4;
		const size_t status_at = cursor; cursor += 4;
		const size_t index6_at = cursor; cursor += 4 + 64;
		cursor = align(cursor, width);
		cursor += width;
		cursor = align(cursor, 8);
		const size_t transmit_at = cursor; cursor += 16;
		cursor = align(cursor, width);
		cursor += 2 * width;
		const size_t metric4_at = cursor; cursor += 8;
		cursor = align(cursor, 8);
		const size_t luid_at = cursor; cursor += 8;
		cursor = align(cursor, width);
		cursor += 2 * width;
		cursor += 4;
		cursor = align(cursor, 4);
		const size_t guid_at = cursor; cursor += 16;
		cursor += 8;
		cursor = align(cursor, width);
		cursor += 2 * width;
		cursor += 130;
		cursor = align(cursor, 4);
		cursor += 8;
		cursor = align(cursor, width);
		cursor += width;
		const size_t record = align(cursor, 8);
		// IP_ADAPTER_UNICAST_ADDRESS_LH: length, flags, next, the socket address, three origins, three lifetimes and the prefix length.
		size_t unicast_cursor = 8 + width;
		const size_t sockaddr_pointer_at = unicast_cursor; unicast_cursor += width;
		const size_t sockaddr_length_at = unicast_cursor; unicast_cursor += 4;
		unicast_cursor = align(unicast_cursor, width);
		const size_t origin_at = unicast_cursor; unicast_cursor += 24;
		const size_t prefix_at = unicast_cursor;
		const size_t unicast_record = align(prefix_at + 1, width);
		// IP_ADAPTER_DNS_SERVER_ADDRESS_XP: length and reserved word, next, then the socket address and its length. Every adapter
		// that is not the loopback one uses the host's DNS servers.
		const auto dns_servers = (flags & skip_dns_server) ? std::vector<std::vector<uint8_t>>() : host_dns_servers();
		const size_t dns_record = align(8 + 2 * width + 4, 8);
		constexpr uint32_t loopback_type = 24;
		size_t needed = 0;
		for (const auto &adapter : adapters) {
			needed += record;
			if (adapter.type != loopback_type)
				for (const auto &server : dns_servers)
					needed += dns_record + align(server.size(), 8);
			if (!(flags & skip_unicast))
				for (const auto &address : adapter.unicast)
					needed += unicast_record + align(address.socket_address.size(), 8);
			needed += 2 * (adapter.name.size() + 1) + 2 * (adapter.name.size() + 1) + 64;
			needed = align(needed, 8);
		}
		const uint32_t capacity = call.load<uint32_t>(call[4]);
		if (!call[3] || capacity < needed) {
			call.store<uint32_t>(call[4], uint32_t(needed));
			call.ret(error_buffer_overflow);
			return;
		}
		std::vector<uint8_t> block(needed, 0);
		const uint64_t base = call[3];
		const auto put32 = [&](size_t at, uint32_t value) { std::memcpy(block.data() + at, &value, 4); };
		const auto put_pointer = [&](size_t at, uint64_t value) { std::memcpy(block.data() + at, &value, width); };
		size_t position = 0, previous = 0;
		for (size_t number = 0; number < adapters.size(); ++number) {
			const auto &adapter = adapters[number];
			const size_t self = position;
			position += record;
			put32(self, uint32_t(record));
			put32(self + 4, adapter.index);
			if (number)
				put_pointer(previous + next_at, base + self);
			previous = self;
			// The adapter name is a GUID string made from the interface index, stable for the interface.
			char guid[64];
			std::snprintf(guid, sizeof(guid), "{00000000-0000-0000-0000-%012x}", adapter.index);
			std::memcpy(block.data() + position, guid, std::strlen(guid) + 1);
			put_pointer(self + name_at, base + position);
			position += 48;
			for (const size_t at : {description_at, friendly_at}) {
				for (size_t character = 0; character < adapter.name.size(); ++character)
					block[position + 2 * character] = uint8_t(adapter.name[character]);
				put_pointer(self + at, base + position);
				position += 2 * (adapter.name.size() + 1);
			}
			put_pointer(self + suffix_at, base + position);
			position += 2;
			position = align(position, 8);
			if (adapter.type != loopback_type) {
				size_t last = 0;
				for (const auto &server : dns_servers) {
					const size_t entry = position, stored = position + dns_record;
					position = stored + align(server.size(), 8);
					put32(entry, uint32_t(dns_record));
					std::memcpy(block.data() + stored, server.data(), server.size());
					put_pointer(entry + 8 + width, base + stored);
					put32(entry + 8 + 2 * width, uint32_t(server.size()));
					put_pointer(last ? last + 8 : self + dns_at, base + entry);
					last = entry;
				}
			}
			std::memcpy(block.data() + self + physical_at, adapter.hardware, 8);
			put32(self + physical_length_at, adapter.hardware_length);
			put32(self + flags_at, 0x10 | 0x80);
			put32(self + mtu_at, adapter.mtu);
			put32(self + type_at, adapter.type);
			const uint64_t luid = interface_luid(adapter.type, adapter.index);
			std::memcpy(block.data() + self + luid_at, &luid, 8);
			put32(self + status_at, adapter.status);
			put32(self + index6_at, adapter.index);
			put32(self + metric4_at, 25);
			put32(self + metric4_at + 4, 25);
			(void)transmit_at;
			(void)guid_at;
			position = align(position, 8);
			if (!(flags & skip_unicast)) {
				size_t last = 0;
				for (const auto &address : adapter.unicast) {
					const size_t entry = position;
					position += unicast_record;
					put32(entry, uint32_t(unicast_record));
					put32(entry + 4, 0);
					const size_t stored = position;
					std::memcpy(block.data() + stored, address.socket_address.data(), address.socket_address.size());
					position += align(address.socket_address.size(), 8);
					put_pointer(entry + sockaddr_pointer_at, base + stored);
					put32(entry + sockaddr_length_at, uint32_t(address.socket_address.size()));
					block[entry + prefix_at] = address.prefix;
					put32(entry + origin_at, 3);
					put32(entry + origin_at + 4, 3);
					put32(entry + origin_at + 8, 4);
					put32(entry + origin_at + 12, 0xffffffffU);
					put32(entry + origin_at + 16, 0xffffffffU);
					put32(entry + origin_at + 20, 0xffffffffU);
					if (last)
						put_pointer(last + 8, base + entry);
					else
						put_pointer(self + unicast_at, base + entry);
					last = entry;
				}
			}
			position = align(position, 8);
		}
		call.write(base, std::span<const uint8_t>(block.data(), std::min(position, block.size())));
		(void)skip_anycast; (void)skip_multicast;
		call.ret(0);
	});
	// FIXED_INFO: the host's name and the first resolver of its configuration, which is the whole server list.
	registry.add("GetNetworkParams", 2, [](ApiCall &call) {
		if (!call[1]) {
			call.ret(error_invalid_parameter);
			return;
		}
		const size_t width = call.pointer_width();
		const size_t list_at = 264 + width, string_size = (width + 36 + width - 1) & ~(width - 1);
		const size_t node_at = list_at + string_size, record = (node_at + 276 + width - 1) & ~(width - 1);
		if (!call[0] || call.load<uint32_t>(call[1]) < record) {
			call.store<uint32_t>(call[1], uint32_t(record));
			call.ret(error_buffer_overflow);
			return;
		}
		std::vector<uint8_t> block(record);
		char host[132] = {};
		::gethostname(host, sizeof(host) - 1);
		std::memcpy(block.data(), host, std::strlen(host));
		std::ifstream configuration("/etc/resolv.conf");
		for (std::string line; std::getline(configuration, line);)
			if (line.starts_with("nameserver ") && line.find(':') == line.npos && line.size() - 11 < 16) {
				std::memcpy(block.data() + list_at + width, line.data() + 11, line.size() - 11);
				break;
			}
		block[node_at] = 1;
		call.write(call[0], std::span<const uint8_t>(block));
		call.ret(0);
	});
	// Color profiles, as an image decoder opens them to read the header: PROFILE names a file (a bare name lives in the system's color
	// directory) or a block of memory, and the profile is read once, whole. PROFILEHEADER is the ICC header with each 32-bit field turned
	// from big-endian to the processor's order.
	const auto open_profile = [&context, &objects](ApiCall &call, bool wide) {
		if (!call[0]) {
			call.fail(87, 0);
			return;
		}
		const uint32_t type = call.load<uint32_t>(call[0]), size = call.load<uint32_t>(call[0] + 2 * call.pointer_width());
		const uint64_t data = call.load_pointer(call[0] + call.pointer_width());
		auto profile = std::make_shared<ColorProfile>();
		if (type == 2 && data && size) {
			const auto bytes = call.read(data, size);
			profile->data.assign(bytes.begin(), bytes.end());
		} else if (type == 1 && data) {
			auto name = wide ? call.wide(data, 260) : widen_ascii(call.narrow(data, 260));
			if (name.find_first_of(u"\\/:") == name.npos)
				name = u"C:\\Windows\\System32\\spool\\drivers\\color\\" + name;
			const auto resolved = context.paths.resolve(name);
			std::ifstream file;
			if (resolved && resolved->exists)
				file.open(resolved->host, std::ios::binary);
			if (!file.is_open()) {
				call.fail(2, 0);
				return;
			}
			profile->data.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
		} else {
			call.fail(87, 0);
			return;
		}
		const auto made = objects.add_object(profile);
		if (made.status) {
			call.fail(8, 0);
			return;
		}
		call.ret(made.value);
	};
	registry.add("OpenColorProfileW", 4, [open_profile](ApiCall &call) { open_profile(call, true); });
	registry.add("OpenColorProfileA", 4, [open_profile](ApiCall &call) { open_profile(call, false); });
	registry.add("CloseColorProfile", 1, [&objects](ApiCall &call) {
		if (!objects.object_as<ColorProfile>(call[0])) {
			call.fail(6, 0);
			return;
		}
		objects.close(call[0]);
		call.ret(1);
	});
	// A profile is valid with a whole header that carries the 'acsp' signature and a size the data holds.
	const auto profile_valid = [](const ColorProfile &profile) {
		const auto &data = profile.data;
		if (data.size() < 128 || data[36] != 'a' || data[37] != 'c' || data[38] != 's' || data[39] != 'p')
			return false;
		const uint32_t size = uint32_t(data[0]) << 24 | uint32_t(data[1]) << 16 | uint32_t(data[2]) << 8 | data[3];
		return size >= 128 && size <= data.size();
	};
	registry.add("IsColorProfileValid", 2, [&objects, profile_valid](ApiCall &call) {
		const auto profile = objects.object_as<ColorProfile>(call[0]);
		if (!profile || !call[1]) {
			call.fail(87, 0);
			return;
		}
		call.store<uint32_t>(call[1], profile_valid(*profile) ? 1 : 0);
		call.ret(1);
	});
	registry.add("GetColorProfileHeader", 2, [&objects, profile_valid](ApiCall &call) {
		const auto profile = objects.object_as<ColorProfile>(call[0]);
		if (!profile || !call[1] || !profile_valid(*profile)) {
			call.fail(profile && call[1] ? 2015 : 87, 0);
			return;
		}
		std::vector<uint8_t> header(profile->data.begin(), profile->data.begin() + 128);
		for (size_t at = 0; at < header.size(); at += 4) {
			std::swap(header[at], header[at + 3]);
			std::swap(header[at + 1], header[at + 2]);
		}
		call.write(call[1], header);
		call.ret(1);
	});
	// The profile's bytes: the size is the answer to a buffer that is missing or too small, which fails.
	registry.add("GetColorProfileFromHandle", 3, [&objects](ApiCall &call) {
		const auto profile = objects.object_as<ColorProfile>(call[0]);
		if (!profile || !call[2]) {
			call.fail(87, 0);
			return;
		}
		const uint32_t capacity = call.load<uint32_t>(call[2]);
		call.store<uint32_t>(call[2], uint32_t(profile->data.size()));
		if (!call[1] || capacity < profile->data.size()) {
			call.fail(122, 0);
			return;
		}
		call.write(call[1], profile->data);
		call.ret(1);
	});
	// The elements of a valid profile, from its tag table after the header: a count, then a signature, an offset and a size for each, all
	// big-endian. An element lies within the profile, or it is not one.
	struct ProfileElement {
		uint32_t tag, offset, size;
	};
	const auto profile_elements = [profile_valid](const ColorProfile &profile) {
		std::vector<ProfileElement> elements;
		const auto &data = profile.data;
		const auto big = [&data](size_t at) {
			return uint32_t(data[at]) << 24 | uint32_t(data[at + 1]) << 16 | uint32_t(data[at + 2]) << 8 | data[at + 3];
		};
		if (!profile_valid(profile) || data.size() < 132)
			return elements;
		const uint32_t count = big(128);
		for (uint32_t index = 0; index < count && 132 + size_t(index + 1) * 12 <= data.size(); ++index) {
			const size_t at = 132 + size_t(index) * 12;
			const ProfileElement element{big(at), big(at + 4), big(at + 8)};
			if (uint64_t(element.offset) + element.size <= data.size())
				elements.push_back(element);
		}
		return elements;
	};
	registry.add("GetCountColorProfileElements", 2, [&objects, profile_valid, profile_elements](ApiCall &call) {
		const auto profile = objects.object_as<ColorProfile>(call[0]);
		if (!profile || !call[1] || !profile_valid(*profile)) {
			call.fail(profile && call[1] ? 2015 : 87, 0);
			return;
		}
		call.store<uint32_t>(call[1], uint32_t(profile_elements(*profile).size()));
		call.ret(1);
	});
	// The tag of an element by its index, which counts from one.
	registry.add("GetColorProfileElementTag", 3, [&objects, profile_elements](ApiCall &call) {
		const auto profile = objects.object_as<ColorProfile>(call[0]);
		if (!profile || !call[2]) {
			call.fail(87, 0);
			return;
		}
		const auto elements = profile_elements(*profile);
		const uint32_t index = call.u32(1);
		if (!index || index > elements.size()) {
			call.fail(87, 0);
			return;
		}
		call.store<uint32_t>(call[2], elements[index - 1].tag);
		call.ret(1);
	});
	registry.add("IsColorProfileTagPresent", 3, [&objects, profile_elements](ApiCall &call) {
		const auto profile = objects.object_as<ColorProfile>(call[0]);
		if (!profile || !call[2]) {
			call.fail(87, 0);
			return;
		}
		const auto elements = profile_elements(*profile);
		const uint32_t tag = call.u32(1);
		call.store<uint32_t>(call[2], std::any_of(elements.begin(), elements.end(), [tag](const auto &element) { return element.tag == tag; }));
		call.ret(1);
	});
	// An element's bytes from an offset into it, as many as the buffer takes. Without a buffer nothing is read: the call fails for want
	// of room and leaves the element's size, which is how a program sizes the buffer for the call that reads. It is a reference when
	// another tag names the same bytes.
	registry.add("GetColorProfileElement", 6, [&objects, profile_elements](ApiCall &call) {
		const auto profile = objects.object_as<ColorProfile>(call[0]);
		if (!profile || !call[3]) {
			call.fail(87, 0);
			return;
		}
		const auto elements = profile_elements(*profile);
		const uint32_t tag = call.u32(1), offset = call.u32(2);
		const auto found = std::find_if(elements.begin(), elements.end(), [tag](const auto &element) { return element.tag == tag; });
		if (found == elements.end()) {
			call.fail(2302, 0);
			return;
		}
		if (!call[4]) {
			call.store<uint32_t>(call[3], found->size);
			call.fail(122, 0);
			return;
		}
		if (offset > found->size) {
			call.fail(87, 0);
			return;
		}
		const uint32_t count = std::min(call.load<uint32_t>(call[3]), found->size - offset);
		call.write(call[4], std::span<const uint8_t>(profile->data.data() + found->offset + offset, count));
		call.store<uint32_t>(call[3], count);
		if (call[5])
			call.store<uint32_t>(call[5], std::any_of(elements.begin(), elements.end(), [&](const auto &element) {
				return element.tag != tag && element.offset == found->offset;
			}));
		call.ret(1);
	});
	// IP_PER_ADAPTER_INFO: autoconfiguration off, then the resolvers of the host's configuration as IP_ADDR_STRING entries, the first
	// in the record and the others chained after it; every adapter shares them.
	registry.add("GetPerAdapterInfo", 3, [](ApiCall &call) {
		if (!call[2]) {
			call.ret(error_invalid_parameter);
			return;
		}
		const auto adapters = host_adapters(AF_INET);
		if (std::none_of(adapters.begin(), adapters.end(), [&](const Adapter &adapter) { return adapter.index == call.u32(0); })) {
			call.ret(error_no_data);
			return;
		}
		std::vector<std::string> servers;
		std::ifstream configuration("/etc/resolv.conf");
		for (std::string line; std::getline(configuration, line);)
			if (line.starts_with("nameserver ") && line.find(':') == line.npos && line.size() - 11 < 16)
				servers.push_back(line.substr(11));
		const size_t width = call.pointer_width();
		const size_t string_size = (width + 36 + width - 1) & ~(width - 1), list_at = 8 + width, record = list_at + string_size;
		const size_t needed = record + (servers.size() > 1 ? (servers.size() - 1) * string_size : 0);
		if (!call[1] || call.load<uint32_t>(call[2]) < needed) {
			call.store<uint32_t>(call[2], uint32_t(needed));
			call.ret(error_buffer_overflow);
			return;
		}
		std::vector<uint8_t> block(needed, 0);
		const uint64_t base = call[1];
		size_t previous = 0;
		for (size_t which = 0; which < servers.size(); ++which) {
			const size_t at = which ? record + (which - 1) * string_size : list_at;
			std::memcpy(block.data() + at + width, servers[which].data(), servers[which].size());
			if (which) {
				const uint64_t next = base + at;
				std::memcpy(block.data() + previous, &next, width);
			}
			previous = at;
		}
		if (!servers.empty()) {
			const uint64_t current = base + list_at;
			std::memcpy(block.data() + 8, &current, width);
		}
		call.write(base, block);
		call.ret(0);
	});
	// The IPv4 adapters in IP_ADAPTER_INFO records, loopback left out; addresses past the first of an adapter are chained after the records.
	registry.add("GetAdaptersInfo", 2, [](ApiCall &call) {
		if (!call[1]) {
			call.ret(error_invalid_parameter);
			return;
		}
		auto adapters = host_adapters(AF_INET);
		adapters.erase(std::remove_if(adapters.begin(), adapters.end(), [](const Adapter &adapter) { return adapter.type == if_type_loopback; }),
			adapters.end());
		if (adapters.empty()) {
			call.ret(error_no_data);
			return;
		}
		const size_t width = call.pointer_width();
		const auto align = [](size_t value, size_t boundary) { return (value + boundary - 1) & ~(boundary - 1); };
		// IP_ADDR_STRING: next, the address and the mask as dotted text, a context.
		const size_t string_size = align(width + 36, width);
		const size_t name_at = width + 4, description_at = name_at + 260, address_length_at = description_at + 132, address_at = address_length_at + 4;
		const size_t index_at = address_at + 8, type_at = index_at + 4, current_at = align(type_at + 8, width);
		const size_t list_at = align(current_at + width, width), gateway_at = list_at + string_size, dhcp_at = gateway_at + string_size;
		const size_t wins_at = dhcp_at + string_size, primary_at = align(wins_at + 4, width), secondary_at = primary_at + string_size;
		const size_t record = secondary_at + string_size + 2 * width;
		size_t extra = 0;
		for (const auto &adapter : adapters)
			extra += (adapter.unicast.size() - 1) * string_size;
		const size_t needed = adapters.size() * record + extra;
		const uint32_t capacity = call.load<uint32_t>(call[1]);
		if (!call[0] || capacity < needed) {
			call.store<uint32_t>(call[1], uint32_t(needed));
			call.ret(error_buffer_overflow);
			return;
		}
		std::vector<uint8_t> block(needed, 0);
		const uint64_t base = call[0];
		const auto put32 = [&](size_t at, uint32_t value) { std::memcpy(block.data() + at, &value, 4); };
		const auto put_pointer = [&](size_t at, uint64_t value) { std::memcpy(block.data() + at, &value, width); };
		const auto put_text = [&](size_t at, const std::string &text) { std::memcpy(block.data() + at, text.data(), text.size()); };
		const auto dotted = [](const uint8_t *bytes) {
			return std::to_string(bytes[0]) + "." + std::to_string(bytes[1]) + "." + std::to_string(bytes[2]) + "." + std::to_string(bytes[3]);
		};
		const auto put_string = [&](size_t at, const uint8_t *address, uint8_t prefix) {
			const uint32_t mask = prefix ? htonl(~uint32_t(0) << (32 - prefix)) : 0;
			put_text(at + width, address ? dotted(address) : "0.0.0.0");
			put_text(at + width + 16, dotted(reinterpret_cast<const uint8_t *>(&mask)));
		};
		size_t chained = adapters.size() * record;
		for (size_t number = 0; number < adapters.size(); ++number) {
			const auto &adapter = adapters[number];
			const size_t self = number * record;
			if (number + 1 < adapters.size())
				put_pointer(self, base + self + record);
			put32(self + width, adapter.index);
			char guid[64];
			std::snprintf(guid, sizeof(guid), "{00000000-0000-0000-0000-%012x}", adapter.index);
			put_text(self + name_at, guid);
			put_text(self + description_at, adapter.name.substr(0, 131));
			put32(self + address_length_at, adapter.hardware_length);
			std::memcpy(block.data() + self + address_at, adapter.hardware, 8);
			put32(self + index_at, adapter.index);
			put32(self + type_at, adapter.type);
			size_t previous = self + list_at;
			for (size_t which = 0; which < adapter.unicast.size(); ++which) {
				const auto &address = adapter.unicast[which];
				size_t at = previous;
				if (which) {
					at = chained;
					chained += string_size;
					put_pointer(previous, base + at);
				}
				put_string(at, address.socket_address.data() + 4, address.prefix);
				previous = at;
			}
			for (const size_t at : {gateway_at, dhcp_at, primary_at, secondary_at})
				put_string(self + at, nullptr, 0);
		}
		call.write(base, block);
		call.ret(0);
	});
	// Winsock events are ordinary manual-reset events.
	registry.add("WSACreateEvent", 0, [&objects](ApiCall &call) {
		const auto made = objects.create_event(0x1f0003, 0, false);
		if (made.status) {
			call.fail(wsa_not_enough_memory, 0);
			return;
		}
		call.ret(made.value);
	});
	registry.add("WSASetEvent", 1, [&objects](ApiCall &call) {
		if (objects.set_event(call[0], true).status) {
			call.fail(wsa_invalid_handle, 0);
			return;
		}
		call.ret(1);
	});
	registry.add("WSAResetEvent", 1, [&objects](ApiCall &call) {
		if (objects.set_event(call[0], false).status) {
			call.fail(wsa_invalid_handle, 0);
			return;
		}
		call.ret(1);
	});
	registry.add("WSACloseEvent", 1, [&objects](ApiCall &call) {
		if (objects.close(call[0])) {
			call.fail(wsa_invalid_handle, 0);
			return;
		}
		call.ret(1);
	});
	// The Winsock wait is the wait for several objects with the same answers: the index of the event, WSA_WAIT_TIMEOUT or
	// WSA_WAIT_IO_COMPLETION.
	registry.add("WSAWaitForMultipleEvents", 5, [&registry](ApiCall &call) {
		const auto wait = registry.find("WaitForMultipleObjectsEx");
		ApiCall inner(call.process, call.environment, {call.u32(0), call[1], call.u32(2), call.u32(3), call.u32(4)});
		wait->second(inner);
		call.ret(inner.result);
	});
	// A change notification waits for an address change that is never reported: the host's interfaces are not watched.
	registry.add("NotifyAddrChange", 2, [](ApiCall &call) { call.ret(call[1] ? error_io_pending : error_not_supported); });
	registry.add("NotifyRouteChange", 2, [](ApiCall &call) { call.ret(call[1] ? error_io_pending : error_not_supported); });
	// The computer name is the host's, in the forms Windows reports it.
	const auto computer_name = [](uint32_t type) -> std::optional<std::u16string> {
		char host[256] = {};
		::gethostname(host, sizeof(host) - 1);
		std::string name(host);
		const auto dot = name.find('.');
		if (type == 0 || type == 4) {
			std::string netbios = name.substr(0, dot);
			for (auto &character : netbios)
				character = char(std::toupper(static_cast<unsigned char>(character)));
			netbios.resize(std::min<size_t>(netbios.size(), 15));
			return std::u16string(netbios.begin(), netbios.end());
		}
		if (type == 1 || type == 5)
			return std::u16string(name.begin(), name.begin() + std::string::difference_type(dot == std::string::npos ? name.size() : dot));
		if (type == 2 || type == 6)
			return dot == std::string::npos ? std::u16string() : std::u16string(name.begin() + std::string::difference_type(dot) + 1, name.end());
		if (type == 3 || type == 7)
			return std::u16string(name.begin(), name.end());
		return std::nullopt;
	};
	const auto report_name = [computer_name](ApiCall &call, uint32_t type, bool wide) {
		const auto name = computer_name(type);
		if (!name || !call[2]) {
			call.fail(error_invalid_parameter, 0);
			return;
		}
		const uint32_t capacity = call.load<uint32_t>(call[2]);
		if (!call[1] || capacity <= name->size()) {
			call.store<uint32_t>(call[2], uint32_t(name->size() + 1));
			call.fail(error_more_data, 0);
			return;
		}
		if (wide)
			call.put_wide(call[1], *name, capacity);
		else
			call.put_narrow(call[1], std::string(name->begin(), name->end()), capacity);
		call.store<uint32_t>(call[2], uint32_t(name->size()));
		call.ret(1);
	};
	// The name goes to the second argument and its length to the third, as in GetComputerName.
	registry.add("GetComputerNameExW", 3, [report_name](ApiCall &call) { report_name(call, call.u32(0), true); });
	registry.add("GetComputerNameExA", 3, [report_name](ApiCall &call) { report_name(call, call.u32(0), false); });
	// Network accounts: the one account of the prefix, a member of Administrators, on a machine in a workgroup. Buffers come from the
	// guest allocator and go back through NetApiBufferFree.
	static constexpr std::u16string_view workgroup = u"WORKGROUP";
	const auto fold = [](std::u16string text) {
		for (auto &character : text)
			if (character >= u'a' && character <= u'z')
				character = char16_t(character - 32);
		return text;
	};
	registry.add("NetUserGetInfo", 4, [&context, fold](ApiCall &call) {
		const auto user = context.paths.user_name();
		if (!call[3]) {
			call.ret(87);
			return;
		}
		call.store_pointer(call[3], 0);
		const auto asked = call[1] ? call.wide(call[1], 256) : std::u16string();
		if (fold(asked) != fold(user)) {
			call.ret(2221);
			return;
		}
		const uint32_t level = call.u32(2);
		if (level != 0 && level != 1) {
			call.ret(124);
			return;
		}
		const size_t width = call.pointer_width();
		const size_t record = level == 0 ? width : width == 4 ? 32 : 56;
		const size_t total = record + (user.size() + 1) * 2 + 2;
		const uint64_t block = context.allocator.allocate(total);
		if (!block) {
			call.ret(8);
			return;
		}
		const uint64_t name = block + record, empty = name + (user.size() + 1) * 2;
		call.put_wide(name, user, user.size() + 1);
		call.store<uint16_t>(empty, 0);
		call.store_pointer(block, name);
		if (level == 1) {
			const size_t word = width;
			call.store_pointer(block + word, 0);
			call.store<uint32_t>(block + 2 * word, 0);
			call.store<uint32_t>(block + 2 * word + 4, 2);
			call.store_pointer(block + 2 * word + 8, empty);
			call.store_pointer(block + 3 * word + 8, empty);
			call.store<uint32_t>(block + 4 * word + 8, 0x10201);
			call.store_pointer(block + (width == 4 ? 28 : 48), empty);
		}
		call.store_pointer(call[3], block);
		call.ret(0);
	});
	registry.add("NetGetJoinInformation", 3, [&context](ApiCall &call) {
		if (!call[1] || !call[2]) {
			call.ret(87);
			return;
		}
		const uint64_t block = context.allocator.allocate((workgroup.size() + 1) * 2);
		if (!block) {
			call.ret(8);
			return;
		}
		call.put_wide(block, workgroup, workgroup.size() + 1);
		call.store_pointer(call[1], block);
		call.store<uint32_t>(call[2], 2);
		call.ret(0);
	});
	// The workstation: this computer, by its NetBIOS name or its host name, an NT platform (PLATFORM_ID_NT) at the real Windows version,
	// with the prefix's one user logged on. Levels 100, 101 and 102 extend the same record; this machine has no LAN Manager directory.
	registry.add("NetWkstaGetInfo", 3, [&context, computer_name, fold](ApiCall &call) {
		if (!call[2]) {
			call.ret(87);
			return;
		}
		call.store_pointer(call[2], 0);
		if (call[0]) {
			auto server = fold(call.wide(call[0], 256));
			if (server.starts_with(u"\\\\"))
				server.erase(0, 2);
			if (!server.empty() && server != fold(*computer_name(0)) && server != fold(*computer_name(1)) && server != fold(*computer_name(3))) {
				call.ret(53);
				return;
			}
		}
		const uint32_t level = call.u32(1);
		if (level != 100 && level != 101 && level != 102) {
			call.ret(124);
			return;
		}
		const auto name = *computer_name(0);
		const size_t width = call.pointer_width();
		const size_t record = level == 100 ? width == 4 ? 20 : 32 : level == 101 ? width == 4 ? 24 : 40 : width == 4 ? 28 : 48;
		const uint64_t block = context.allocator.allocate(record + (name.size() + 1) * 2 + (workgroup.size() + 1) * 2 + 2);
		if (!block) {
			call.ret(8);
			return;
		}
		const uint64_t computer = block + record, group = computer + (name.size() + 1) * 2, empty = group + (workgroup.size() + 1) * 2;
		call.put_wide(computer, name, name.size() + 1);
		call.put_wide(group, workgroup, workgroup.size() + 1);
		call.store<uint16_t>(empty, 0);
		const auto version = activation_contexts().system_version();
		call.store<uint32_t>(block, 500);
		call.store_pointer(block + width, computer);
		call.store_pointer(block + 2 * width, group);
		call.store<uint32_t>(block + 3 * width, version.major);
		call.store<uint32_t>(block + 3 * width + 4, version.minor);
		if (level >= 101)
			call.store_pointer(block + 3 * width + 8, empty);
		if (level == 102)
			call.store<uint32_t>(block + 4 * width + 8, 1);
		call.store_pointer(call[2], block);
		call.ret(0);
	});
	registry.add("NetApiBufferFree", 1, [&context](ApiCall &call) {
		if (call[0])
			context.allocator.release(call[0]);
		call.ret(0);
	});
	// A local profile that stays (PT_LOCAL is zero).
	registry.add("GetProfileType", 1, [](ApiCall &call) {
		if (!call[0]) {
			call.fail(87, 0);
			return;
		}
		call.store<uint32_t>(call[0], 0);
		call.ret(1);
	});
	registry.add("CancelIPChangeNotify", 1, [](ApiCall &call) { call.ret(1); });
	// No enclave technology is present.
	registry.add("IsEnclaveTypeSupported", 1, [](ApiCall &call) { call.fail(50, 0); });
	// Logging on as another account needs credentials this machine cannot check.
	registry.add("LogonUserW", 6, [](ApiCall &call) {
		if (call[5])
			call.store_pointer(call[5], 0);
		call.fail(1326, 0);
	});
	registry.add("IsUserCetAvailableInEnvironment", 1, [](ApiCall &call) { call.ret(0); });
	// Group policy never changes here, so a registration has nothing to signal.
	registry.add("RegisterGPNotification", 2, [](ApiCall &call) { call.ret(1); });
	registry.add("UnregisterGPNotification", 1, [](ApiCall &call) { call.ret(1); });
	// Performance counters: there is no counter provider, so a query cannot be made (PDH_CSTATUS_NO_OBJECT).
	registry.add("PdhOpenQueryW", 3, [](ApiCall &call) {
		if (call[2])
			call.store_pointer(call[2], 0);
		call.ret(0xc0000bb8U);
	});
	// The account name: the size counts the terminator, both on the way in and when the buffer is too small.
	for (const bool wide : {true, false})
		registry.add(wide ? "GetUserNameW" : "GetUserNameA", 2, [&context, wide](ApiCall &call) {
			const auto name = context.paths.user_name();
			if (!call[1]) {
				call.fail(error_invalid_parameter, 0);
				return;
			}
			const uint32_t capacity = call.load<uint32_t>(call[1]);
			if (!call[0] || capacity <= name.size()) {
				call.store<uint32_t>(call[1], uint32_t(name.size() + 1));
				call.fail(122, 0);
				return;
			}
			if (wide)
				call.put_wide(call[0], name, capacity);
			else
				call.put_narrow(call[0], to_utf8(name), capacity);
			call.store<uint32_t>(call[1], uint32_t(name.size() + 1));
			call.ret(1);
		});
	// The account in the formats a machine outside a domain has: SAM-compatible (computer\user) and the display name.
	registry.add("GetUserNameExW", 3, [&context, computer_name](ApiCall &call) {
		const auto user = context.paths.user_name();
		std::u16string name;
		if (call.u32(0) == 2)
			name = computer_name(0).value_or(u"RAVEN") + u"\\" + user;
		else if (call.u32(0) == 3)
			name = user;
		else {
			call.fail(1332, 0);
			return;
		}
		if (!call[2]) {
			call.fail(error_invalid_parameter, 0);
			return;
		}
		const uint32_t capacity = call.load<uint32_t>(call[2]);
		if (!call[1] || capacity <= name.size()) {
			call.store<uint32_t>(call[2], uint32_t(name.size() + 1));
			call.fail(error_more_data, 0);
			return;
		}
		call.put_wide(call[1], name, capacity);
		call.store<uint32_t>(call[2], uint32_t(name.size()));
		call.ret(1);
	});
	// The machine is in a workgroup, not a domain: its directory object has no name, as on a Windows computer that joined none.
	registry.add("GetComputerObjectNameW", 3, [](ApiCall &call) { call.fail(1351, 0); });
	registry.add("GetComputerObjectNameA", 3, [](ApiCall &call) { call.fail(1351, 0); });
	// A buffer too small for the name, or none, gets the size it needs and ERROR_BUFFER_OVERFLOW (GetComputerNameEx answers ERROR_MORE_DATA).
	registry.add("GetComputerNameW", 2, [computer_name](ApiCall &call) {
		const auto name = computer_name(0);
		if (!call[1]) {
			call.fail(error_invalid_parameter, 0);
			return;
		}
		const uint32_t capacity = call.load<uint32_t>(call[1]);
		if (!call[0] || capacity <= name->size()) {
			call.store<uint32_t>(call[1], uint32_t(name->size() + 1));
			call.fail(111, 0);
			return;
		}
		call.put_wide(call[0], *name, capacity);
		call.store<uint32_t>(call[1], uint32_t(name->size()));
		call.ret(1);
	});
	// A buffer too small for the name, or none, gets the size it needs and ERROR_BUFFER_OVERFLOW (GetComputerNameEx answers ERROR_MORE_DATA).
	registry.add("GetComputerNameA", 2, [computer_name](ApiCall &call) {
		const auto name = computer_name(0);
		if (!call[1]) {
			call.fail(error_invalid_parameter, 0);
			return;
		}
		const uint32_t capacity = call.load<uint32_t>(call[1]);
		if (!call[0] || capacity <= name->size()) {
			call.store<uint32_t>(call[1], uint32_t(name->size() + 1));
			call.fail(111, 0);
			return;
		}
		call.put_narrow(call[0], std::string(name->begin(), name->end()), capacity);
		call.store<uint32_t>(call[1], uint32_t(name->size()));
		call.ret(1);
	});
	// Device enumeration finds nothing: the set opens, holds no interfaces and closes.
	// The setup classes Windows installs and their GUIDs; a name resolves to its class, compared without regard to case.
	static const std::pair<std::u16string_view, std::array<uint8_t, 16>> setup_classes[] = {
		{u"DiskDrive", {0x67, 0xe9, 0x36, 0x4d, 0x25, 0xe3, 0xce, 0x11, 0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18}},
		{u"Display", {0x68, 0xe9, 0x36, 0x4d, 0x25, 0xe3, 0xce, 0x11, 0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18}},
		{u"Keyboard", {0x6b, 0xe9, 0x36, 0x4d, 0x25, 0xe3, 0xce, 0x11, 0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18}},
		{u"Media", {0x6c, 0xe9, 0x36, 0x4d, 0x25, 0xe3, 0xce, 0x11, 0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18}},
		{u"Monitor", {0x6e, 0xe9, 0x36, 0x4d, 0x25, 0xe3, 0xce, 0x11, 0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18}},
		{u"Mouse", {0x6f, 0xe9, 0x36, 0x4d, 0x25, 0xe3, 0xce, 0x11, 0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18}},
		{u"Net", {0x72, 0xe9, 0x36, 0x4d, 0x25, 0xe3, 0xce, 0x11, 0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18}},
		{u"Ports", {0x78, 0xe9, 0x36, 0x4d, 0x25, 0xe3, 0xce, 0x11, 0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18}},
		{u"System", {0x7d, 0xe9, 0x36, 0x4d, 0x25, 0xe3, 0xce, 0x11, 0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18}},
		{u"HIDClass", {0xa0, 0x17, 0x5a, 0x74, 0xd3, 0x74, 0xd0, 0x11, 0xb6, 0xfe, 0x00, 0xa0, 0xc9, 0x0f, 0x57, 0xda}},
		{u"USB", {0x60, 0x9e, 0xfc, 0x36, 0x65, 0xc4, 0xcf, 0x11, 0x80, 0x56, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}},
		{u"Processor", {0xc3, 0x7d, 0x12, 0x50, 0x36, 0x0f, 0x5e, 0x41, 0xa6, 0xcc, 0x4c, 0xb3, 0xbe, 0x91, 0x0b, 0x65}},
		{u"AudioEndpoint", {0x18, 0xe1, 0xfc, 0xc1, 0xdf, 0xa7, 0x7a, 0x4a, 0xb9, 0xe5, 0x2e, 0x7c, 0x76, 0x4e, 0x8b, 0x52}},
	};
	// SetupDiClassGuidsFromName[Ex](name, list, size, required[, machine, reserved]): the GUIDs of the classes with that name.
	const auto class_guids = [](ApiCall &call, bool ansi) {
		if (!call[0] || !call[3]) {
			call.fail(87, 0);
			return;
		}
		const auto name = ansi ? [&] { const auto text = call.narrow(call[0], 64); return std::u16string(text.begin(), text.end()); }() : call.wide(call[0], 64);
		const auto fold = [](std::u16string_view text) {
			std::u16string lower(text);
			for (auto &c : lower)
				if (c >= u'A' && c <= u'Z')
					c = char16_t(c + 32);
			return lower;
		};
		std::vector<const std::array<uint8_t, 16> *> found;
		for (const auto &[class_name, guid] : setup_classes)
			if (fold(class_name) == fold(name))
				found.push_back(&guid);
		call.store<uint32_t>(call[3], uint32_t(found.size()));
		if (found.size() > call.u32(2)) {
			call.fail(122, 0);
			return;
		}
		for (size_t index = 0; index < found.size(); ++index)
			call.write(call[1] + index * 16, std::vector<uint8_t>(found[index]->begin(), found[index]->end()));
		call.ret(1);
	};
	registry.add("SetupDiClassGuidsFromNameW", 4, [class_guids](ApiCall &call) { class_guids(call, false); });
	registry.add("SetupDiClassGuidsFromNameA", 4, [class_guids](ApiCall &call) { class_guids(call, true); });
	registry.add("SetupDiClassGuidsFromNameExW", 6, [class_guids](ApiCall &call) { class_guids(call, false); });
	registry.add("SetupDiClassGuidsFromNameExA", 6, [class_guids](ApiCall &call) { class_guids(call, true); });
	registry.add("SetupDiGetClassDevsW", 4, [&objects](ApiCall &call) {
		const auto made = objects.add_object(std::make_shared<DeviceInfoSet>());
		if (made.status) {
			call.fail(8, UINT64_MAX);
			return;
		}
		call.ret(made.value);
	});
	// The device sets here are empty: enumerating their devices ends at once, and every interface list holds only its terminator.
	registry.add("SetupDiEnumDeviceInfo", 3, [&objects](ApiCall &call) {
		if (!objects.object_as<DeviceInfoSet>(call[0])) {
			call.fail(6, 0);
			return;
		}
		call.fail(error_no_more_items, 0);
	});
	for (const char *name : {"CM_Get_Device_Interface_List_SizeW", "CM_Get_Device_Interface_List_SizeA"})
		registry.add(name, 4, [](ApiCall &call) {
			if (!call[0]) {
				call.ret(3);
				return;
			}
			call.store<uint32_t>(call[0], 1);
			call.ret(0);
		});
	registry.add("CM_Get_Device_Interface_ListW", 5, [](ApiCall &call) {
		if (!call[2] || !call.u32(3)) {
			call.ret(3);
			return;
		}
		call.store<uint16_t>(call[2], 0);
		call.ret(0);
	});
	registry.add("CM_Get_Device_Interface_ListA", 5, [](ApiCall &call) {
		if (!call[2] || !call.u32(3)) {
			call.ret(3);
			return;
		}
		call.store<uint8_t>(call[2], 0);
		call.ret(0);
	});
	registry.add("SetupDiEnumDeviceInterfaces", 5, [&objects](ApiCall &call) {
		if (!objects.object_as<DeviceInfoSet>(call[0])) {
			call.fail(6, 0);
			return;
		}
		call.fail(error_no_more_items, 0);
	});
	registry.add("SetupDiDestroyDeviceInfoList", 1, [&objects](ApiCall &call) {
		if (!objects.object_as<DeviceInfoSet>(call[0])) {
			call.fail(6, 0);
			return;
		}
		objects.close(call[0]);
		call.ret(1);
	});
	registry.add("EvtQuery", 4, [&objects](ApiCall &call) {
		const auto made = objects.add_object(std::make_shared<EventQuery>());
		if (made.status) {
			call.fail(8, 0);
			return;
		}
		call.ret(made.value);
	});
	registry.add("EvtNext", 6, [&objects](ApiCall &call) {
		if (!objects.object_as<EventQuery>(call[0])) {
			call.fail(6, 0);
			return;
		}
		if (call[4])
			call.store<uint32_t>(call[4], 0);
		call.fail(error_no_more_items, 0);
	});
	// No log service keeps channels here: every channel is one that does not exist, and programs treat that as logging being off.
	constexpr uint32_t error_evt_channel_not_found = 15007;
	registry.add("EvtOpenChannelConfig", 3, [](ApiCall &call) { call.fail(error_evt_channel_not_found, 0); });
	registry.add("EvtSubscribe", 8, [](ApiCall &call) { call.fail(error_evt_channel_not_found, 0); });
	registry.add("EvtGetChannelConfigProperty", 6, [](ApiCall &call) { call.fail(6, 0); });
	registry.add("EvtSetChannelConfigProperty", 4, [](ApiCall &call) { call.fail(6, 0); });
	registry.add("EvtSaveChannelConfig", 2, [](ApiCall &call) { call.fail(6, 0); });
	registry.add("EvtClose", 1, [&objects](ApiCall &call) {
		if (!objects.object_as<EventQuery>(call[0])) {
			call.fail(6, 0);
			return;
		}
		objects.close(call[0]);
		call.ret(1);
	});
	// A device context has no color profile assigned.
	registry.add("GetICMProfileW", 3, [](ApiCall &call) { call.fail(2, 0); });
	// Device notifications are registered and never sent: the host reports no device arrivals to the program.
	registry.add("RegisterDeviceNotificationW", 3, [&objects](ApiCall &call) {
		const auto made = objects.add_object(std::make_shared<DeviceInfoSet>());
		if (made.status) {
			call.fail(8, 0);
			return;
		}
		call.ret(made.value);
	});
	registry.add("RegisterDeviceNotificationA", 3, [&objects](ApiCall &call) {
		const auto made = objects.add_object(std::make_shared<DeviceInfoSet>());
		if (made.status) {
			call.fail(8, 0);
			return;
		}
		call.ret(made.value);
	});
	registry.add("UnregisterDeviceNotification", 1, [&objects](ApiCall &call) {
		if (!objects.object_as<DeviceInfoSet>(call[0])) {
			call.fail(6, 0);
			return;
		}
		objects.close(call[0]);
		call.ret(1);
	});
	registry.add("EvtCreateRenderContext", 4, [&objects](ApiCall &call) {
		const auto made = objects.add_object(std::make_shared<EventQuery>());
		if (made.status) {
			call.fail(8, 0);
			return;
		}
		call.ret(made.value);
	});
	// Firmware tables: the SMBIOS provider ('RSMB') has one table, a header for SMBIOS 3.0 followed by the end-of-table structure alone,
	// as on a machine whose firmware describes nothing; the ACPI and raw firmware providers have none.
	constexpr uint32_t provider_smbios = 0x52534d42;
	registry.add("EnumSystemFirmwareTables", 3, [](ApiCall &call) {
		if (call.u32(0) != provider_smbios) {
			call.ret(0);
			return;
		}
		if (call[1] && call.u32(2) >= 4)
			call.store<uint32_t>(call[1], 0);
		call.ret(4);
	});
	registry.add("GetSystemFirmwareTable", 4, [](ApiCall &call) {
		if (call.u32(0) != provider_smbios) {
			call.fail(1168, 0);
			return;
		}
		const std::vector<uint8_t> table{0, 3, 0, 0, 6, 0, 0, 0, 127, 4, 0xff, 0xff, 0, 0};
		if (call.u32(3) < table.size() || !call[2]) {
			call.fail(122, table.size());
			return;
		}
		call.write(call[2], table);
		call.ret(table.size());
	});
	// What the thread's queue holds: the high word the kinds of message waiting, the low word the ones that arrived since the last call.
	registry.add("GetQueueStatus", 1, [&context](ApiCall &call) {
		const uint32_t kinds = call.u32(0);
		// QS_EVENT (0x2000) is among the kinds a caller may ask about, though no message here is of that kind.
		if (kinds & ~0x3dffU) { call.fail(87, 0); return; }
		const uint32_t status = context.queue_status ? context.queue_status(context.threads.current_id(), kinds, true) : 0;
		if (!status && context.queue_quiet) context.queue_quiet(context.threads.current_id());
		call.ret(status);
	});
	// Only keyboard and mouse-button input counts here, not posted messages, motion, timers or paint.
	registry.add("GetInputState", 0, [&context](ApiCall &call) {
		const bool input = context.queue_status && (context.queue_status(context.threads.current_id(), 5, false) >> 16);
		if (!input && context.queue_quiet) context.queue_quiet(context.threads.current_id());
		call.ret(input ? 1 : 0);
	});
	// Whether the message being handled was sent from another thread that waits for the reply: the window procedures of a program run
	// on the thread that sent to them, so the answer is no (ISMEX_NOSEND).
	registry.add("InSendMessage", 0, [](ApiCall &call) { call.ret(0); });
	// Every thread already has the message queue and window state a GUI thread needs, so each one is a GUI thread and the conversion
	// IsGUIThread(TRUE) asks for has nothing to do.
	registry.add("IsGUIThread", 1, [](ApiCall &call) { call.ret(1); });
	// The message filter that keeps lower integrity processes out: the prefix has no integrity levels, so every change is accepted
	// (the per-window form is with the window functions).
	registry.add("ChangeWindowMessageFilter", 2, [](ApiCall &call) { call.ret(1); });
	registry.add("InSendMessageEx", 1, [](ApiCall &call) { call.ret(0); });
	// Power information: the processors with their frequencies from the host, a machine on mains power with no battery, and no sleep states.
	const auto power_information = [](ApiCall &call) {
		constexpr uint32_t status_success = 0, status_buffer_too_small = 0xc0000023U, status_invalid_parameter = 0xc000000dU;
		constexpr uint32_t platform_information = 66;
		const uint32_t level = call.u32(0);
		std::vector<uint8_t> data;
		if (level == 11) {
			// PROCESSOR_POWER_INFORMATION per processor: number, maximum, current and limit in MHz, idle states.
			const long count = std::max<long>(1, ::sysconf(_SC_NPROCESSORS_ONLN));
			for (long index = 0; index < count; ++index) {
				const auto read_khz = [&](const char *file) -> uint32_t {
					std::ifstream input("/sys/devices/system/cpu/cpu" + std::to_string(index) + "/cpufreq/" + file);
					uint64_t khz = 0;
					input >> khz;
					return uint32_t(khz / 1000);
				};
				uint32_t maximum = read_khz("cpuinfo_max_freq"), current = read_khz("scaling_cur_freq");
				if (!maximum) {
					std::ifstream cpuinfo("/proc/cpuinfo");
					for (std::string line; std::getline(cpuinfo, line);)
						if (line.starts_with("cpu MHz")) {
							maximum = uint32_t(std::stod(line.substr(line.find(':') + 1)));
							break;
						}
				}
				if (!current)
					current = maximum;
				const uint32_t fields[6] = {uint32_t(index), maximum, current, maximum, 0, 0};
				const auto raw = reinterpret_cast<const uint8_t *>(fields);
				data.insert(data.end(), raw, raw + sizeof(fields));
			}
		} else if (level == 5) {
			// SYSTEM_BATTERY_STATE: AC line on, no battery present.
			data.assign(32, 0);
			data[0] = 1;
		} else if (level == 4) {
			data.assign(76, 0);
		} else if (level == platform_information) {
			if (call[1] || call.u32(2) || !call[3]) {
				call.ret(status_invalid_parameter);
				return;
			}
			// POWER_PLATFORM_INFORMATION is one BOOLEAN. The guest has no connected standby.
			data.assign(1, 0);
		} else {
			call.ret(status_invalid_parameter);
			return;
		}
		if (!call[3] || call.u32(4) < data.size()) {
			call.ret(status_buffer_too_small);
			return;
		}
		call.write(call[3], data);
		call.ret(status_success);
	};
	registry.add("CallNtPowerInformation", 5, power_information);
	registry.add("NtPowerInformation", 5, power_information);
	// Interrupt time is the monotonic clock in 100 ns ticks, which does not run while the host sleeps.
	const auto interrupt_time = [](ApiCall &call) {
		if (!call[0]) {
			call.fail(87);
			return;
		}
		timespec now{};
		::clock_gettime(CLOCK_MONOTONIC, &now);
		call.store<uint64_t>(call[0], (uint64_t(now.tv_sec) * 1000000000ULL + uint64_t(now.tv_nsec)) / 100);
		call.ret(1);
	};
	registry.add("QueryUnbiasedInterruptTime", 1, interrupt_time);
	registry.add("QueryUnbiasedInterruptTimePrecise", 1, [interrupt_time](ApiCall &call) {
		interrupt_time(call);
		call.ret(1);
	});
	registry.add("QueryInterruptTimePrecise", 1, [](ApiCall &call) {
		if (!call[0]) {
			call.fail(87);
			return;
		}
		timespec now{};
		::clock_gettime(CLOCK_BOOTTIME, &now);
		call.store<uint64_t>(call[0], (uint64_t(now.tv_sec) * 1000000000ULL + uint64_t(now.tv_nsec)) / 100);
	});
	// The user's region is United States; the keyboard layout is US English.
	registry.add("GetUserGeoID", 1, [](ApiCall &call) { call.ret(244); });
	// The region's two-letter code; the count includes the terminator, and a call without a buffer asks for it.
	registry.add("GetUserDefaultGeoName", 2, [](ApiCall &call) {
		constexpr std::u16string_view name = u"US";
		if (!call[0] || call.i32(1) <= 0) {
			call.ret(call.i32(1) == 0 ? uint32_t(name.size() + 1) : 0);
			return;
		}
		if (size_t(call.i32(1)) <= name.size()) {
			call.fail(122, 0);
			return;
		}
		call.put_wide(call[0], name, size_t(call.i32(1)));
		call.ret(uint32_t(name.size() + 1));
	});
	// GetGeoInfoA and W tell the United States' names, in ASCII either way; the count includes the terminator.
	for (const bool wide : {true, false})
		registry.add(wide ? "GetGeoInfoW" : "GetGeoInfoA", 5, [wide](ApiCall &call) {
			if (call.u32(0) != 244) {
				call.fail(87, 0);
				return;
			}
			std::u16string text;
			switch (call.u32(1)) {
			case 4: text = u"US"; break;
			case 5: text = u"USA"; break;
			case 8: text = u"United States"; break;
			case 9: text = u"United States"; break;
			default:
				call.fail(87, 0);
				return;
			}
			if (call[2] && call.i32(3) > 0) {
				if (size_t(call.i32(3)) <= text.size()) {
					call.fail(122, 0);
					return;
				}
				if (wide)
					call.put_wide(call[2], text, size_t(call.i32(3)));
				else
					call.put_narrow(call[2], std::string(text.begin(), text.end()), size_t(call.i32(3)));
			}
			call.ret(text.size() + 1);
		});
	// GetGeoInfoEx(location, type, buffer, characters): a region's codes, name and currency; the count includes the terminator, and a
	// call without a buffer asks for it.
	registry.add("GetGeoInfoEx", 4, [](ApiCall &call) {
		const GeoRegion *region = call[0] ? geo_region(call.wide(call[0], 8)) : nullptr;
		if (!region) {
			call.fail(87, 0);
			return;
		}
		std::u16string_view text;
		switch (call.u32(1)) {
		case 4: case 17: text = region->two; break; // GEO_ISO2, GEO_NAME
		case 5: text = region->three; break; // GEO_ISO3
		case 8: text = region->name; break; // GEO_FRIENDLYNAME
		case 12: text = region->number; break; // GEO_ISO_UN_NUMBER
		case 15: text = region->currency; break; // GEO_CURRENCYCODE
		case 16: text = region->symbol; break; // GEO_CURRENCYSYMBOL
		default:
			call.fail(1004, 0);
			return;
		}
		if (call[2] && call.i32(3) > 0) {
			if (size_t(call.i32(3)) <= text.size()) {
				call.fail(122, 0);
				return;
			}
			call.put_wide(call[2], std::u16string(text), size_t(call.i32(3)));
		}
		call.ret(text.size() + 1);
	});
	// win32u's NtCreateCompositionInputSink(description, sink): the window manager's input for a composed window, which the Windows App
	// SDK asks for by name. The description starts with its size; its other fields are not read, as input reaches the window through its
	// messages here. The sink is a handle of its own that nothing signals, which the program closes.
	registry.add("NtCreateCompositionInputSink", 2, [&context](ApiCall &call) {
		if (!call[0] || !call[1] || call.load<uint32_t>(call[0]) < 16) {
			call.ret(0xc000000dU);
			return;
		}
		const auto made = context.objects.create_event(0x1f0003, 0, false);
		if (made.status) {
			call.ret(made.status);
			return;
		}
		call.store_pointer(call[1], made.value);
		call.ret(0);
	});
	registry.add("GetKeyboardLayoutList", 2, [](ApiCall &call) {
		if (call.i32(0) > 0 && call[1])
			call.store_pointer(call[1], 0x04090409);
		call.ret(1);
	});
	// The drives the prefix has (NativePaths::drives). GetLogicalDriveStrings lists their roots.
	const auto drives = [&context] { return context.paths.drives(); };
	registry.add("GetLogicalDrives", 0, [drives](ApiCall &call) { call.ret(drives()); });
	// QueryDosDevice: each drive of the prefix is its volume device (NativePaths::volume_device); without a name, the list of
	// the drives' device names.
	for (const bool wide : {true, false})
		registry.add(wide ? "QueryDosDeviceW" : "QueryDosDeviceA", 3, [drives, wide](ApiCall &call) {
			const uint32_t mask = drives(), capacity = call.u32(2);
			std::u16string result;
			if (!call[0]) {
				for (char16_t letter = u'A'; letter <= u'Z'; ++letter)
					if (mask & (1u << (letter - u'A')))
						result += std::u16string{letter, u':', 0};
			} else {
				const auto name = wide ? call.wide(call[0], 64) : widen_ascii(call.narrow(call[0], 64));
				const char16_t letter = name.size() == 2 && name[1] == u':' ? char16_t(name[0] & ~0x20) : 0;
				if (!letter || letter < u'A' || letter > u'Z' || !(mask & (1u << (letter - u'A')))) {
					call.fail(2);
					return;
				}
				result = NativePaths::volume_device(letter) + std::u16string(1, 0);
			}
			result.push_back(0);
			if (capacity < result.size()) {
				call.fail(122);
				return;
			}
			if (wide) {
				std::vector<uint8_t> bytes(result.size() * 2);
				std::memcpy(bytes.data(), result.data(), bytes.size());
				call.write(call[1], bytes);
			} else {
				std::vector<uint8_t> bytes(result.begin(), result.end());
				call.write(call[1], bytes);
			}
			call.ret(result.size());
		});
	// The volumes: one for each drive (NativePaths::volume_name). FindFirstVolume lists them in letter order, and each is mounted at its
	// drive's root alone.
	const auto volume_name = [](char16_t letter) { return NativePaths::volume_name(letter); };
	const auto volume_letter = [drives, volume_name](const std::u16string &name) -> char16_t {
		const uint32_t mask = drives();
		for (char16_t letter = u'A'; letter <= u'Z'; ++letter)
			if ((mask & (1u << (letter - u'A'))) && volume_name(letter) == name)
				return letter;
		return 0;
	};
	// A name and its terminator into a buffer of the given characters; a buffer too small fails with ERROR_FILENAME_EXCED_RANGE.
	const auto put_volume = [](ApiCall &call, uint64_t buffer, uint32_t capacity, const std::u16string &name) {
		if (capacity <= name.size()) {
			call.fail(206);
			return;
		}
		call.put_wide(buffer, name, capacity);
		call.ret(1);
	};
	registry.add("FindFirstVolumeW", 2, [&objects, drives, volume_name, put_volume](ApiCall &call) {
		auto list = std::make_shared<FindObject>();
		const uint32_t mask = drives();
		for (char16_t letter = u'A'; letter <= u'Z'; ++letter)
			if (mask & (1u << (letter - u'A')))
				list->entries.push_back({volume_name(letter), 0, 0, 0, 0, 0});
		const auto made = objects.add_object(list);
		if (made.status || list->entries.empty()) {
			call.fail(made.status ? 8 : 18, UINT64_MAX);
			return;
		}
		list->next = 1;
		put_volume(call, call[0], call.u32(1), list->entries[0].name);
		if (call.result)
			call.ret(made.value);
		else
			objects.close(made.value);
	});
	registry.add("FindNextVolumeW", 3, [&objects, put_volume](ApiCall &call) {
		const auto list = objects.object_as<FindObject>(call[0]);
		if (!list) {
			call.fail(6);
			return;
		}
		if (list->next >= list->entries.size()) {
			call.fail(18);
			return;
		}
		put_volume(call, call[1], call.u32(2), list->entries[list->next].name);
		if (call.result)
			++list->next;
	});
	registry.add("FindVolumeClose", 1, [&objects](ApiCall &call) {
		if (!objects.object_as<FindObject>(call[0]) || objects.close(call[0])) {
			call.fail(6);
			return;
		}
		call.ret(1);
	});
	// A drive's root, with its trailing backslash, is the mount point of its volume.
	registry.add("GetVolumeNameForVolumeMountPointW", 3, [drives, volume_name, put_volume](ApiCall &call) {
		const auto point = call.wide(call[0], 260);
		const char16_t letter = point.size() == 3 && point[1] == u':' && point[2] == u'\\' ? char16_t(point[0] & ~0x20) : 0;
		if (point.empty() || point.back() != u'\\') {
			call.fail(87);
			return;
		}
		if (!letter || letter < u'A' || letter > u'Z' || !(drives() & (1u << (letter - u'A')))) {
			call.fail(4390);
			return;
		}
		put_volume(call, call[1], call.u32(2), volume_name(letter));
	});
	// The paths a volume is mounted at, as a list of strings ending with an empty one; the count of characters it takes is reported.
	registry.add("GetVolumePathNamesForVolumeNameW", 4, [volume_letter](ApiCall &call) {
		const char16_t letter = volume_letter(call.wide(call[0], 260));
		if (!letter) {
			call.fail(87);
			return;
		}
		const std::u16string list{letter, u':', u'\\', 0, 0};
		if (call[3])
			call.store<uint32_t>(call[3], uint32_t(list.size()));
		if (call.u32(2) < list.size()) {
			call.fail(234);
			return;
		}
		std::vector<uint8_t> bytes(list.size() * 2);
		std::memcpy(bytes.data(), list.data(), bytes.size());
		call.write(call[1], bytes);
		call.ret(1);
	});
	for (const bool wide : {true, false})
		registry.add(wide ? "GetLogicalDriveStringsW" : "GetLogicalDriveStringsA", 2, [drives, wide](ApiCall &call) {
			std::u16string text;
			const uint32_t mask = drives();
			for (char16_t letter = u'A'; letter <= u'Z'; ++letter)
				if (mask & (1u << (letter - u'A')))
					text += std::u16string{letter, u':', u'\\', 0};
			if (call.u32(0) <= text.size()) {
				call.ret(text.size() + 1);
				return;
			}
			if (wide) call.put_wide(call[1], text, text.size() + 1);
			else call.put_narrow(call[1], to_utf8(text), text.size() + 1);
			call.ret(text.size());
		});
	// A drive's volume: an NTFS volume whose serial number is the host device's, as GetFileInformationByHandle gives it, so a drive and
	// an open file on it agree. The other fields, from the second argument on, are the same however the volume is named.
	const auto volume_fields = [](ApiCall &call, bool wide, uint32_t serial) {
		const auto put_text = [&](uint64_t address, uint32_t capacity, std::string_view text) {
			if (!address || !capacity)
				return;
			if (wide) call.put_wide(address, widen_ascii(std::string(text)), capacity);
			else call.put_narrow(address, std::string(text), capacity);
		};
		put_text(call[1], call.u32(2), "");
		if (call[3])
			call.store<uint32_t>(call[3], serial);
		if (call[4])
			call.store<uint32_t>(call[4], 255);
		if (call[5])
			call.store<uint32_t>(call[5], 0x0000000f);
		put_text(call[6], call.u32(7), "NTFS");
		call.ret(1);
	};
	for (const bool wide : {true, false})
		registry.add(wide ? "GetVolumeInformationW" : "GetVolumeInformationA", 8, [&context, volume_fields, wide](ApiCall &call) {
			// No root names the current drive's.
			const auto root = context.paths.resolve(call[0] ? (wide ? call.wide(call[0], 260) : widen_ascii(call.narrow(call[0], 260))) : u"\\");
			struct stat metadata{};
			if (!root || !root->exists || ::stat(root->host.c_str(), &metadata)) {
				call.fail(3);
				return;
			}
			volume_fields(call, wide, uint32_t(metadata.st_dev));
		});
	// The volume of an open file or directory, its serial the host device's as GetFileInformationByHandle gives it.
	registry.add("GetVolumeInformationByHandleW", 8, [&objects, volume_fields](ApiCall &call) {
		const auto file = objects.object_as<FileObject>(call[0]);
		struct stat metadata{};
		if (::fstat(file ? file->descriptor : objects.descriptor(call[0]), &metadata)) {
			call.fail(6);
			return;
		}
		volume_fields(call, true, uint32_t(metadata.st_dev));
	});
	// DPI awareness contexts are the pseudo handles -1 to -5; the process is system DPI aware at 96 dots per inch.
	const auto awareness_of = [](uint64_t context) -> int32_t {
		switch (int64_t(context)) {
		case -1: case -5: return 0;
		case -2: return 1;
		case -3: case -4: return 2;
		default: return -1;
		}
	};
	registry.add("GetAwarenessFromDpiAwarenessContext", 1, [awareness_of](ApiCall &call) { call.ret(uint32_t(awareness_of(call[0]))); });
	// The DPI a context draws at: 96 for an unaware or system aware one, as the system's DPI is 96; none (0) for a per-monitor context,
	// whose DPI is the monitor's, or for a context that is not one.
	registry.add("GetDpiFromDpiAwarenessContext", 1, [awareness_of](ApiCall &call) {
		const int32_t awareness = awareness_of(call[0]);
		call.ret(awareness == 0 || awareness == 1 ? 96 : 0);
	});
	// Two contexts are equal when they are the same context, not when they share an awareness: per-monitor aware and its second version,
	// unaware and unaware with GDI scaling, are different contexts (WPF tells them apart to keep the bounds of each display per context).
	registry.add("AreDpiAwarenessContextsEqual", 2, [awareness_of](ApiCall &call) {
		if (awareness_of(call[0]) < 0 || awareness_of(call[1]) < 0) {
			call.fail(87);
			return;
		}
		call.ret(int64_t(call[0]) == int64_t(call[1]));
	});
	registry.add("GetWindowDpiAwarenessContext", 1, [](ApiCall &call) { call.ret(uint64_t(-2)); });
	registry.add("GetClassWord", 2, [](ApiCall &call) { call.ret(0); });
	// The cursor is whatever the program set last; none is shown by the host.
	registry.add("GetCursor", 0, [](ApiCall &call) { call.ret(0); });
	// The root of a path's volume: the drive letter and a separator.
	registry.add("GetVolumePathNameW", 3, [](ApiCall &call) {
		if (!call[0] || !call[1]) {
			call.fail(87);
			return;
		}
		const auto path = call.wide(call[0], 32768);
		std::u16string root;
		if (path.size() >= 2 && path[1] == u':')
			root = path.substr(0, 2) + u"\\";
		else
			root = u"C:\\";
		if (call.u32(2) <= root.size()) {
			call.fail(122);
			return;
		}
		call.put_wide(call[1], root, call.u32(2));
		call.ret(1);
	});
	// Writing a crash dump is not provided.
	registry.add("MiniDumpWriteDump", 7, [](ApiCall &call) { call.fail(120); });
	// Window event hooks are accepted and never called: the host reports no accessibility events.
	registry.add("SetWinEventHook", 7, [&objects](ApiCall &call) {
		const auto made = objects.add_object(std::make_shared<DeviceInfoSet>());
		if (made.status) {
			call.fail(8, 0);
			return;
		}
		call.ret(made.value);
	});
	registry.add("UnhookWinEvent", 1, [&objects](ApiCall &call) {
		if (!objects.object_as<DeviceInfoSet>(call[0])) {
			call.fail(6, 0);
			return;
		}
		objects.close(call[0]);
		call.ret(1);
	});
	registry.add("WTSGetActiveConsoleSessionId", 0, [](ApiCall &call) { call.ret(native_session_id); });
	const auto set_dll_directory = [&context](ApiCall &call, bool wide) {
		std::optional<std::u16string> path;
		if (call[0]) path = wide ? call.wide(call[0]) : from_ansi(call.narrow(call[0]), context.launch.ansi_code_page);
		if (!context.paths.set_dll_directory(std::move(path))) { call.fail(123); return; }
		call.ret(1);
	};
	registry.add("SetDllDirectoryW", 1, [set_dll_directory](ApiCall &call) { set_dll_directory(call, true); });
	registry.add("SetDllDirectoryA", 1, [set_dll_directory](ApiCall &call) { set_dll_directory(call, false); });
	// The folder SetDllDirectory added, empty when there is none: the length without the terminator when it fits, else the size the
	// buffer needs with it.
	registry.add("GetDllDirectoryW", 2, [&context](ApiCall &call) {
		const auto &folder = context.paths.dll_directory();
		const std::u16string text = folder ? *folder : std::u16string();
		const size_t capacity = call.u32(0);
		if (capacity <= text.size()) {
			call.ret(text.size() + 1);
			return;
		}
		call.put_wide(call[1], text, capacity);
		call.ret(text.size());
	});
	registry.add("GetDllDirectoryA", 2, [&context](ApiCall &call) {
		const auto &folder = context.paths.dll_directory();
		const std::string text = folder ? to_ansi(*folder, context.launch.ansi_code_page) : std::string();
		const size_t capacity = call.u32(0);
		if (capacity <= text.size()) {
			call.ret(text.size() + 1);
			return;
		}
		call.put_narrow(call[1], text, capacity);
		call.ret(text.size());
	});
	// The interface a packet to an address would leave by: the first adapter that is up and is not the loopback one, else the loopback.
	const auto best_interface = [](ApiCall &call) {
		if (!call[1]) {
			call.fail(87);
			return;
		}
		uint32_t chosen = 0, loopback = 0;
		for (const auto &adapter : host_adapters(0)) {
			if (adapter.status != 1)
				continue;
			if (adapter.type == if_type_loopback)
				loopback = adapter.index;
			else if (!chosen)
				chosen = adapter.index;
		}
		if (!chosen)
			chosen = loopback;
		if (!chosen) {
			call.ret(1231);
			return;
		}
		call.store<uint32_t>(call[1], chosen);
		call.ret(0);
	};
	registry.add("GetBestInterface", 2, best_interface);
	registry.add("GetBestInterfaceEx", 2, best_interface);
	// The interfaces of the host as the older table calls report them: MIB_IFROW records, which a program reads to learn how the machine
	// is networked before it opens its first socket, and whose absence it cannot tell from a machine without a network. GetIfEntry names
	// one by the index the record already holds, GetIfTable carries them all behind a count, GetNumberOfInterfaces counts them.
	registry.add("GetIfEntry", 1, [](ApiCall &call) {
		if (!call[0]) {
			call.fail(error_invalid_parameter, error_invalid_parameter);
			return;
		}
		// The index the record already holds says which interface is asked about; the error code it fails with is what it returns.
		const uint32_t index = call.load<uint32_t>(call[0] + 512);
		const auto interfaces = host_interfaces();
		const auto found = std::find_if(interfaces.begin(), interfaces.end(), [&](const HostInterface &interface) { return interface.index == index; });
		if (index == 0 || found == interfaces.end()) {
			call.fail(error_invalid_parameter, error_invalid_parameter);
			return;
		}
		const auto row = mib_if_row(*found);
		call.write(call[0], row);
		call.ret(0);
	});
	registry.add("GetNumberOfInterfaces", 1, [](ApiCall &call) {
		if (!call[0]) {
			call.fail(error_invalid_parameter, error_invalid_parameter);
			return;
		}
		call.store<uint32_t>(call[0], uint32_t(host_interfaces().size()));
		call.ret(0);
	});
	// GetIfTable(table, size, order): the count, then the rows, in the order the system lists them or by index when sorted.
	registry.add("GetIfTable", 3, [](ApiCall &call) {
		if (!call[1]) {
			call.fail(error_invalid_parameter, error_invalid_parameter);
			return;
		}
		auto interfaces = host_interfaces();
		if (call[2])
			std::sort(interfaces.begin(), interfaces.end(), [](const HostInterface &left, const HostInterface &right) { return left.index < right.index; });
		const size_t needed = 4 + interfaces.size() * mib_if_row_size;
		const uint32_t capacity = call.load<uint32_t>(call[1]);
		// A table that does not fit is not written, and the size it needs is given back to the caller.
		if (!call[0] || capacity < needed) {
			call.store<uint32_t>(call[1], uint32_t(needed));
			call.ret(error_insufficient_buffer);
			return;
		}
		std::vector<uint8_t> table(needed, 0);
		const uint32_t count = uint32_t(interfaces.size());
		std::memcpy(table.data(), &count, 4);
		for (size_t number = 0; number < interfaces.size(); ++number) {
			const auto row = mib_if_row(interfaces[number]);
			std::memcpy(table.data() + 4 + number * mib_if_row_size, row.data(), row.size());
		}
		call.write(call[0], table);
		call.store<uint32_t>(call[1], uint32_t(needed));
		call.ret(0);
	});
	// GetBestRoute2: the host's own choice of route, found by connecting a datagram socket to the destination (which sends nothing):
	// the address it is bound to is the best source, and the adapter holding that address the interface. The MIB_IPFORWARD_ROW2 names
	// that interface and the destination as a host route; the next hop is not known from here and stays unspecified.
	registry.add("GetBestRoute2", 7, [](ApiCall &call) {
		if (!call[3] || !call[5] || !call[6]) {
			call.ret(87);
			return;
		}
		auto destination = call.read(call[3], 28);
		const uint16_t windows_family = uint16_t(destination[0] | destination[1] << 8);
		const int family = windows_family == 2 ? AF_INET : windows_family == 23 ? AF_INET6 : -1;
		if (family < 0) {
			call.ret(87);
			return;
		}
		sockaddr_storage target{};
		std::memcpy(&target, destination.data(), family == AF_INET ? sizeof(sockaddr_in) : sizeof(sockaddr_in6));
		target.ss_family = sa_family_t(family);
		const int probe = ::socket(family, SOCK_DGRAM | SOCK_CLOEXEC, 0);
		sockaddr_storage source{};
		socklen_t length = sizeof(source);
		const socklen_t size = family == AF_INET ? sizeof(sockaddr_in) : sizeof(sockaddr_in6);
		if (family == AF_INET) reinterpret_cast<sockaddr_in &>(target).sin_port = htons(9);
		else reinterpret_cast<sockaddr_in6 &>(target).sin6_port = htons(9);
		const bool routed = probe >= 0 && !::connect(probe, reinterpret_cast<const sockaddr *>(&target), size) &&
			!::getsockname(probe, reinterpret_cast<sockaddr *>(&source), &length);
		if (probe >= 0)
			::close(probe);
		if (!routed) {
			call.ret(1231);
			return;
		}
		uint32_t index = 0, type = 0;
		for (const auto &adapter : host_adapters(0))
			for (const auto &address : adapter.unicast)
				if (address.socket_address.size() >= (family == AF_INET ? 8u : 24u) &&
					std::memcmp(address.socket_address.data() + (family == AF_INET ? 4 : 8),
						family == AF_INET ? static_cast<const void *>(&reinterpret_cast<sockaddr_in &>(source).sin_addr)
										  : static_cast<const void *>(&reinterpret_cast<sockaddr_in6 &>(source).sin6_addr),
						family == AF_INET ? 4 : 16) == 0) {
					index = adapter.index;
					type = adapter.type;
				}
		std::vector<uint8_t> best(28, 0);
		std::memcpy(best.data(), &source, size);
		best[0] = uint8_t(windows_family);
		best[1] = 0;
		best[2] = best[3] = 0;
		call.write(call[6], best);
		// MIB_IPFORWARD_ROW2: the interface LUID and index, the destination prefix (address and length), the next hop, then the
		// lifetimes, metric, protocol and flags.
		std::vector<uint8_t> row(104, 0);
		const uint64_t luid = interface_luid(type, index);
		std::memcpy(row.data(), &luid, 8);
		std::memcpy(row.data() + 8, &index, 4);
		std::memcpy(row.data() + 12, destination.data(), 28);
		row[40] = family == AF_INET ? 32 : 128;
		row[44] = uint8_t(windows_family);
		const uint32_t forever = 0xffffffffU;
		std::memcpy(row.data() + 76, &forever, 4);
		std::memcpy(row.data() + 80, &forever, 4);
		call.write(call[5], row);
		call.ret(0);
	});
	// The class of human interface devices; none is present.
	registry.add("HidD_GetHidGuid", 1, [](ApiCall &call) {
		static const uint8_t guid[16] = {0xb2, 0x55, 0x1e, 0x4d, 0x6f, 0xf1, 0xcf, 0x11, 0x88, 0xcb, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30};
		if (call[0])
			call.write(call[0], std::span<const uint8_t>(guid, 16));
	});
	// Device interface notifications are accepted and never sent.
	registry.add("CM_Register_Notification", 4, [&objects](ApiCall &call) {
		const auto made = objects.add_object(std::make_shared<DeviceInfoSet>());
		if (made.status || !call[2]) {
			call.ret(made.status ? 0x3 : 0x1b);
			return;
		}
		call.store_pointer(call[2], made.value);
		call.ret(0);
	});
	registry.add("CM_Unregister_Notification", 1, [&objects](ApiCall &call) {
		objects.close(call[0]);
		call.ret(0);
	});
	// The scheduling class of the process, kept as the program sets it; the host does not change how the process is scheduled.
	auto priority_class = std::make_shared<uint32_t>(0x20);
	registry.add("GetPriorityClass", 1, [priority_class](ApiCall &call) { call.ret(*priority_class); });
	// Host memory is the kernel's to manage: the limits a program asks for are advice, which Windows may ignore as well.
	registry.add("SetProcessWorkingSetSize", 3, [](ApiCall &call) { call.ret(1); });
	registry.add("SetProcessWorkingSetSizeEx", 4, [](ApiCall &call) { call.ret(1); });
	// The documented default limits, 50 and 345 pages, neither of them enforced: the host decides what stays resident.
	const auto working_set = [](ApiCall &call, bool extended) {
		if (!call[1] || !call[2] || (extended && !call[3])) {
			call.fail(87);
			return;
		}
		call.store_pointer(call[1], 50 * 4096);
		call.store_pointer(call[2], 345 * 4096);
		if (extended)
			call.store<uint32_t>(call[3], 0x2 | 0x8);
		call.ret(1);
	};
	registry.add("GetProcessWorkingSetSize", 3, [working_set](ApiCall &call) { working_set(call, false); });
	registry.add("GetProcessWorkingSetSizeEx", 4, [working_set](ApiCall &call) { working_set(call, true); });
	registry.add("SetPriorityClass", 2, [priority_class](ApiCall &call) {
		const uint32_t value = call.u32(1);
		if (value != 0x20 && value != 0x40 && value != 0x80 && value != 0x100 && value != 0x4000 && value != 0x8000 && value != 0x00100000 && value != 0x00200000) {
			call.fail(87);
			return;
		}
		*priority_class = value;
		call.ret(1);
	});
	// Prefetching memory is a hint: the pages are the host's to keep.
	registry.add("PrefetchVirtualMemory", 4, [](ApiCall &call) { call.ret(1); });
	// Power setting notifications are registered and never sent.
	registry.add("RegisterPowerSettingNotification", 3, [&objects](ApiCall &call) {
		const auto made = objects.add_object(std::make_shared<DeviceInfoSet>());
		if (made.status) {
			call.fail(8, 0);
			return;
		}
		call.ret(made.value);
	});
	registry.add("UnregisterPowerSettingNotification", 1, [&objects](ApiCall &call) {
		objects.close(call[0]);
		call.ret(1);
	});
	// The same subscription for a callback or a service: a handle the caller gives back, as no power setting changes here.
	registry.add("PowerSettingRegisterNotification", 4, [&objects](ApiCall &call) {
		if (!call[0] || !call[2] || !call[3]) {
			call.ret(87);
			return;
		}
		const auto made = objects.add_object(std::make_shared<DeviceInfoSet>());
		if (made.status) {
			call.ret(8);
			return;
		}
		call.store_pointer(call[3], made.value);
		call.ret(0);
	});
	registry.add("PowerSettingUnregisterNotification", 1, [&objects](ApiCall &call) {
		call.ret(objects.object_as<DeviceInfoSet>(call[0]) && !objects.close(call[0]) ? 0 : 6);
	});
	// The sessions a desktop machine has: services apart in session 0, the user at the console in session 1.
	registry.add("WTSEnumerateSessionsW", 5, [&context](ApiCall &call) {
		if (call[1] || call.u32(2) != 1 || !call[3] || !call[4]) {
			call.fail(87, 0);
			return;
		}
		const std::u16string services = u"Services", console = u"Console";
		const size_t record = call.pointer_width() == 4 ? 12 : 24, width = call.pointer_width();
		const uint64_t block = context.allocator.allocate(2 * record + (services.size() + console.size() + 2) * 2);
		if (!block) {
			call.fail(8, 0);
			return;
		}
		const uint64_t first = block + 2 * record, second = first + (services.size() + 1) * 2;
		call.put_wide(first, services, services.size() + 1);
		call.put_wide(second, console, console.size() + 1);
		call.store<uint32_t>(block, 0);
		call.store_pointer(block + width, first);
		call.store<uint32_t>(block + 2 * width, 4);
		call.store<uint32_t>(block + record, 1);
		call.store_pointer(block + record + width, second);
		call.store<uint32_t>(block + record + 2 * width, 0);
		call.store_pointer(call[3], block);
		call.store<uint32_t>(call[4], 2);
		call.ret(1);
	});
	registry.add("WTSQuerySessionInformationW", 5, [&context, computer_name](ApiCall &call) {
		if (!call[3] || !call[4] || call.u32(1) > 1) {
			call.fail(87, 0);
			return;
		}
		const uint32_t session = call.u32(1);
		std::u16string text;
		std::optional<uint32_t> number;
		switch (call.u32(2)) {
		case 4: number = session; break;
		case 5: text = session ? context.paths.user_name() : u""; break;
		case 6: text = session ? u"Console" : u"Services"; break;
		case 7: text = session ? computer_name(0).value_or(u"RAVEN") : u""; break;
		case 8: number = session ? 0U : 4U; break;
		default: call.fail(1, 0); return;
		}
		const size_t size = number ? 4 : (text.size() + 1) * 2;
		const uint64_t block = context.allocator.allocate(size);
		if (!block) {
			call.fail(8, 0);
			return;
		}
		if (number)
			call.store<uint32_t>(block, *number);
		else
			call.put_wide(block, text, text.size() + 1);
		call.store_pointer(call[3], block);
		call.store<uint32_t>(call[4], uint32_t(size));
		call.ret(1);
	});
	registry.add("WTSQueryUserToken", 2, [&context, &objects](ApiCall &call) {
		if (!call[1] || call.u32(0) != 1) {
			call.fail(call[1] ? 7022 : 87, 0);
			return;
		}
		const auto made = objects.add_object(context.process_token);
		if (made.status) {
			call.fail(8, 0);
			return;
		}
		objects.set_access(made.value, 0xf01ff);
		call.store_pointer(call[1], made.value);
		call.ret(1);
	});
	// There is one user and its hive is always loaded, so a profile is its current user key.
	registry.add("LoadUserProfileW", 2, [](ApiCall &call) {
		if (!call[0] || !call[1]) {
			call.fail(87, 0);
			return;
		}
		call.store_pointer(call[1] + (call.pointer_width() == 4 ? 28 : 48), 0x80000001ULL);
		call.ret(1);
	});
	registry.add("UnloadUserProfile", 2, [](ApiCall &call) { call.ret(1); });
	registry.add("GetUserProfileDirectoryW", 3, [&context](ApiCall &call) {
		if (!call[0] || !call[2]) {
			call.fail(87, 0);
			return;
		}
		const auto profile = context.paths.user_profile();
		const uint32_t room = call.load<uint32_t>(call[2]);
		call.store<uint32_t>(call[2], uint32_t(profile.size() + 1));
		if (!call[1] || room <= profile.size()) {
			call.fail(122, 0);
			return;
		}
		call.put_wide(call[1], profile, profile.size() + 1);
		call.ret(1);
	});
	// Scheduling and desktop hints a single user runtime has no use for.
	registry.add("IsWindowRedirectedForPrint", 1, [](ApiCall &call) { call.ret(0); });
	registry.add("RegisterTouchHitTestingWindow", 2, [](ApiCall &call) { call.ret(1); });
	// PM_DESKTOP (POWER_PLATFORM_ROLE).
	registry.add("PowerDeterminePlatformRoleEx", 1, [](ApiCall &call) { call.ret(1); });
	registry.add("SHGetSettings", 2, [](ApiCall &call) {
		if (call[0])
			call.store<uint32_t>(call[0], 0);
	});
	// SYSPAL_STATIC: a true color display has no palette to give up.
	registry.add("GetSystemPaletteUse", 1, [](ApiCall &call) { call.ret(1); });
	registry.add("InheritWindowMonitor", 2, [](ApiCall &call) { call.ret(1); });
	registry.add("IsImmersiveProcess", 1, [](ApiCall &call) { call.ret(0); });
	registry.add("ImmGetProperty", 2, [](ApiCall &call) { call.ret(0); });
	// INPUT_MESSAGE_SOURCE: no device and no origin is known for a message.
	registry.add("GetCurrentInputMessageSource", 1, [](ApiCall &call) {
		call.store<uint64_t>(call[0], 0);
		call.ret(1);
	});
	registry.add("GetCurrentProcessExplicitAppUserModelID", 1, [](ApiCall &call) {
		call.store_pointer(call[0], 0);
		call.ret(0x80004005U);
	});
	// The newer interface calls name an interface by a LUID or a GUID, which no interface here has: the rows of MIB_IF_ROW2 carry a GUID
	// of their own that nothing else refers to, so they are left to the older MIB_IFROW calls, which go by the index.
	// DnsQueryConfig(type, flags, adapter, reserved, buffer, length): the resolver's settings. Known here are the server list (6), an
	// IP4_ARRAY of the host's IPv4 servers, and the host name, plain (12 to 14) or full (15 to 17; the host has no DNS domain of its own),
	// each wide, ANSI or UTF-8.
	// With DNS_CONFIG_FLAG_ALLOC the answer goes in a block that LocalFree releases and the buffer receives its address; otherwise a
	// buffer that is missing or short gets the length needed and ERROR_MORE_DATA. The status is returned, not set as the last error.
	registry.add("DnsQueryConfig", 6, [&context](ApiCall &call) {
		const uint32_t type = call.u32(0);
		std::vector<uint8_t> answer;
		if (type == 6) {
			std::vector<uint32_t> servers;
			for (const auto &server : host_dns_servers())
				if (server[0] == AF_INET) {
					uint32_t address;
					std::memcpy(&address, server.data() + 4, 4);
					servers.push_back(address);
				}
			if (servers.empty()) {
				call.ret(9852);
				return;
			}
			answer.resize(4 + 4 * servers.size());
			const uint32_t count = uint32_t(servers.size());
			std::memcpy(answer.data(), &count, 4);
			std::memcpy(answer.data() + 4, servers.data(), 4 * servers.size());
		} else if (type >= 12 && type <= 17) {
			char name[256] = {};
			::gethostname(name, sizeof(name) - 1);
			const std::string_view text(name);
			if ((type - 12) % 3 == 0) {
				for (const char character : text) {
					answer.push_back(uint8_t(character));
					answer.push_back(0);
				}
				answer.insert(answer.end(), {0, 0});
			} else {
				answer.assign(text.begin(), text.end());
				answer.push_back(0);
			}
		} else {
			call.ret(error_invalid_parameter);
			return;
		}
		if (!call[5]) {
			call.ret(error_invalid_parameter);
			return;
		}
		if (call.u32(1) & 1) {
			const uint64_t block = context.allocator.allocate(answer.size());
			if (!block || !call[4]) {
				call.ret(block ? error_invalid_parameter : 14);
				return;
			}
			call.write(block, answer);
			call.store_pointer(call[4], block);
			call.store<uint32_t>(call[5], uint32_t(answer.size()));
			call.ret(0);
			return;
		}
		const uint32_t capacity = call.load<uint32_t>(call[5]);
		call.store<uint32_t>(call[5], uint32_t(answer.size()));
		if (!call[4] || capacity < answer.size()) {
			call.ret(error_more_data);
			return;
		}
		call.write(call[4], answer);
		call.ret(0);
	});
	registry.add("ConvertInterfaceGuidToLuid", 2, [](ApiCall &call) { call.ret(1168); });
	// A LUID is made from the interface's type and index (interface_luid), so the conversions go both ways over the host's interfaces.
	// An interface's name is its type's word and the index in the LUID, as "ethernet_2"; a type without a word is named "iftype" and
	// its number. They return their error code rather than setting the thread's last error.
	const auto find_interface = [](auto &&matches) -> std::optional<HostInterface> {
		for (const auto &interface : host_interfaces())
			if (matches(interface))
				return interface;
		return std::nullopt;
	};
	static constexpr std::array<std::pair<uint32_t, std::string_view>, 6> type_words{{{1, "other"}, {if_type_ethernet, "ethernet"},
		{23, "ppp"}, {if_type_loopback, "loopback"}, {if_type_wireless, "wireless"}, {131, "tunnel"}}};
	const auto interface_name = [](uint64_t luid) {
		const uint32_t type = uint32_t(luid >> 48), index = uint32_t(luid >> 24) & 0xffffff;
		for (const auto &[number, word] : type_words)
			if (number == type)
				return std::string(word) + "_" + std::to_string(index);
		return "iftype" + std::to_string(type) + "_" + std::to_string(index);
	};
	// The decimal number a whole string spells, if it is one of at most eight digits.
	const auto decimal = [](std::string_view digits) -> std::optional<uint32_t> {
		if (digits.empty() || digits.size() > 8)
			return std::nullopt;
		uint32_t value = 0;
		for (const char digit : digits) {
			if (digit < '0' || digit > '9')
				return std::nullopt;
			value = value * 10 + uint32_t(digit - '0');
		}
		return value;
	};
	const auto name_luid = [decimal](std::string_view name) -> std::optional<uint64_t> {
		const size_t separator = name.rfind('_');
		if (separator == std::string_view::npos)
			return std::nullopt;
		const auto index = decimal(name.substr(separator + 1));
		const auto word = name.substr(0, separator);
		std::optional<uint32_t> type;
		for (const auto &[number, known] : type_words)
			if (word == known)
				type = number;
		if (!type && word.starts_with("iftype"))
			type = decimal(word.substr(6));
		if (!index || !type || *index > 0xffffff || *type > 0xffff)
			return std::nullopt;
		return interface_luid(*type, *index);
	};
	registry.add("ConvertInterfaceIndexToLuid", 2, [find_interface](ApiCall &call) {
		if (!call[1]) {
			call.ret(error_invalid_parameter);
			return;
		}
		const uint32_t index = call.u32(0);
		const auto found = find_interface([index](const HostInterface &interface) { return index && interface.index == index; });
		call.store<uint64_t>(call[1], found ? interface_luid(found->type, found->index) : 0);
		call.ret(found ? 0 : 2);
	});
	registry.add("ConvertInterfaceLuidToIndex", 2, [find_interface](ApiCall &call) {
		if (!call[0] || !call[1]) {
			call.ret(error_invalid_parameter);
			return;
		}
		const uint64_t luid = call.load<uint64_t>(call[0]);
		const auto found = find_interface([luid](const HostInterface &interface) { return interface_luid(interface.type, interface.index) == luid; });
		call.store<uint32_t>(call[1], found ? found->index : 0);
		call.ret(found ? 0 : 2);
	});
	for (const bool wide : {false, true}) {
		registry.add(wide ? "ConvertInterfaceLuidToNameW" : "ConvertInterfaceLuidToNameA", 3, [interface_name, wide](ApiCall &call) {
			if (!call[0] || !call[1]) {
				call.ret(error_invalid_parameter);
				return;
			}
			const auto name = interface_name(call.load<uint64_t>(call[0]));
			const size_t capacity = size_t(call[2]);
			if (capacity <= name.size()) {
				call.ret(8);
				return;
			}
			if (wide)
				call.put_wide(call[1], std::u16string(name.begin(), name.end()), capacity);
			else
				call.put_narrow(call[1], name, capacity);
			call.ret(0);
		});
		registry.add(wide ? "ConvertInterfaceNameToLuidW" : "ConvertInterfaceNameToLuidA", 2, [name_luid, wide](ApiCall &call) {
			if (!call[0] || !call[1]) {
				call.ret(error_invalid_parameter);
				return;
			}
			std::string name;
			if (wide) {
				for (const char16_t character : call.wide(call[0], 257))
					name.push_back(character < 0x80 ? char(character) : '?');
			} else {
				name = call.narrow(call[0], 257);
			}
			const auto luid = name_luid(name);
			if (!luid) {
				call.ret(123);
				return;
			}
			call.store<uint64_t>(call[1], *luid);
			call.ret(0);
		});
	}
	// GetIfEntry2 finds the row by its LUID, or by its index when the LUID is zero; GetIfTable2 and GetIfTable2Ex give every row in a block
	// they allocate, the count first and the rows from offset 8, which FreeMibTable releases.
	registry.add("GetIfEntry2", 1, [](ApiCall &call) {
		if (!call[0]) {
			call.ret(error_invalid_parameter);
			return;
		}
		const uint64_t luid = call.load<uint64_t>(call[0]);
		const uint32_t index = call.load<uint32_t>(call[0] + 8);
		const auto interfaces = host_interfaces();
		const auto found = std::find_if(interfaces.begin(), interfaces.end(), [&](const HostInterface &interface) {
			return luid ? interface_luid(interface.type, interface.index) == luid : interface.index == index;
		});
		if (found == interfaces.end() || (!luid && !index)) {
			call.ret(2);
			return;
		}
		call.write(call[0], mib_if_row2(*found));
		call.ret(0);
	});
	const auto if_table2 = [&context](ApiCall &call, uint64_t output) {
		if (!output) {
			call.ret(error_invalid_parameter);
			return;
		}
		const auto interfaces = host_interfaces();
		std::vector<uint8_t> table(8 + interfaces.size() * mib_if_row2_size, 0);
		const uint32_t count = uint32_t(interfaces.size());
		std::memcpy(table.data(), &count, 4);
		for (size_t number = 0; number < interfaces.size(); ++number) {
			const auto row = mib_if_row2(interfaces[number]);
			std::memcpy(table.data() + 8 + number * mib_if_row2_size, row.data(), row.size());
		}
		const uint64_t block = context.allocator.allocate(table.size(), false);
		if (!block) {
			call.ret(8);
			return;
		}
		call.write(block, table);
		call.store_pointer(output, block);
		call.ret(0);
	};
	registry.add("GetIfTable2", 1, [if_table2](ApiCall &call) { if_table2(call, call[0]); });
	registry.add("GetIfTable2Ex", 2, [if_table2](ApiCall &call) { if_table2(call, call[1]); });
	// GetUnicastIpAddressTable(family, table): every address of the host's interfaces as a MIB_UNICASTIPADDRESS_ROW in a block
	// FreeMibTable releases, the count first and the 80-byte rows from offset 8. The host has settled its addresses, so their duplicate
	// address detection is over (IpDadStatePreferred) and they live for ever; where they came from is not known here (origin other).
	// GetAnycastIpAddressTable gives the anycast ones, of which a host has none: an empty table, which Windows gives too.
	const auto address_table = [&context](ApiCall &call, bool anycast) {
		const uint32_t family = call.u32(0);
		if (!call[1] || (family != 0 && family != AF_INET && family != windows_inet6)) {
			call.ret(error_invalid_parameter);
			return;
		}
		const size_t row_size = anycast ? 48 : 80;
		std::vector<uint8_t> table(8, 0);
		if (!anycast)
			for (const auto &adapter : host_adapters(family))
				for (const auto &address : adapter.unicast) {
					std::vector<uint8_t> row(row_size, 0);
					std::memcpy(row.data(), address.socket_address.data(), std::min<size_t>(address.socket_address.size(), 28));
					const uint64_t luid = interface_luid(adapter.type, adapter.index);
					std::memcpy(row.data() + 32, &luid, 8);
					std::memcpy(row.data() + 40, &adapter.index, 4);
					const uint32_t forever = UINT32_MAX, preferred = 4;
					std::memcpy(row.data() + 52, &forever, 4);
					std::memcpy(row.data() + 56, &forever, 4);
					row[60] = address.prefix;
					std::memcpy(row.data() + 64, &preferred, 4);
					// An IPv6 address carries its scope in the socket address; the row repeats it.
					if (address.socket_address.size() >= 28)
						std::memcpy(row.data() + 68, address.socket_address.data() + 24, 4);
					table.insert(table.end(), row.begin(), row.end());
				}
		const uint32_t count = uint32_t((table.size() - 8) / row_size);
		std::memcpy(table.data(), &count, 4);
		const uint64_t block = context.allocator.allocate(table.size(), false);
		if (!block) {
			call.ret(8);
			return;
		}
		call.write(block, table);
		call.store_pointer(call[1], block);
		call.ret(0);
	};
	// An IPv4 prefix length and its mask in network byte order: a length over 32 fails and leaves INADDR_NONE, a mask with a gap fails.
	registry.add("ConvertLengthToIpv4Mask", 2, [](ApiCall &call) {
		const uint32_t length = call.u32(0);
		if (!call[1]) {
			call.ret(error_invalid_parameter);
			return;
		}
		if (length > 32) {
			call.store<uint32_t>(call[1], UINT32_MAX);
			call.ret(error_invalid_parameter);
			return;
		}
		call.store<uint32_t>(call[1], htonl(length ? UINT32_MAX << (32 - length) : 0));
		call.ret(0);
	});
	registry.add("ConvertIpv4MaskToLength", 2, [](ApiCall &call) {
		const uint32_t mask = ntohl(call.u32(0));
		const uint8_t length = uint8_t(__builtin_popcount(mask));
		if (!call[1] || mask != (length ? UINT32_MAX << (32 - length) : 0)) {
			call.ret(error_invalid_parameter);
			return;
		}
		call.store<uint8_t>(call[1], length);
		call.ret(0);
	});
	registry.add("GetUnicastIpAddressTable", 2, [address_table](ApiCall &call) { address_table(call, false); });
	registry.add("GetAnycastIpAddressTable", 2, [address_table](ApiCall &call) { address_table(call, true); });
	registry.add("FreeMibTable", 1, [&context](ApiCall &call) {
		if (call[0])
			context.allocator.release(call[0]);
		call.ret(0);
	});
	registry.add("SetProcessInformation", 4, [](ApiCall &call) { call.ret(1); });
	registry.add("SetProcessPriorityBoost", 2, [](ApiCall &call) { call.ret(1); });
	registry.add("SetUserObjectInformationW", 4, [](ApiCall &call) { call.ret(1); });
	registry.add("IsWinEventHookInstalled", 1, [](ApiCall &call) { call.ret(0); });
	registry.add("WTSFreeMemory", 1, [&context](ApiCall &call) {
		if (call[0])
			context.allocator.release(call[0]);
	});
	// No input method editor is installed.
	registry.add("ImmGetIMEFileNameW", 3, [](ApiCall &call) { call.ret(0); });
	registry.add("ImmGetIMEFileNameA", 3, [](ApiCall &call) { call.ret(0); });
	// The policies of a desktop program, which has no package: each call succeeds and names the classic desktop's behaviour, as the
	// AppPolicy* enumerations number it.
	static constexpr std::pair<const char *, uint32_t> policies[] = {{"AppPolicyGetThreadInitializationType", 0}, {"AppPolicyGetClrCompat", 1},
		{"AppPolicyGetWindowingModel", 2}, {"AppPolicyGetProcessTerminationMethod", 0}, {"AppPolicyGetShowDeveloperDiagnostic", 1},
		{"AppPolicyGetCreateFileAccess", 0}, {"AppPolicyGetLifecycleManagement", 0}, {"AppPolicyGetMediaFoundationCodecLoading", 0}};
	for (const auto &[name, value] : policies)
		registry.add(name, 2, [value](ApiCall &call) {
			if (!call[1]) {
				call.ret(87);
				return;
			}
			call.store<uint32_t>(call[1], value);
			call.ret(0);
		});
	// Error reporting takes the modules a runtime names for its crash reports, the blocks and files to add to one and the programs to leave
	// out of them; no report is ever sent, so each registration succeeds with S_OK and keeps nothing.
	for (const auto name : {"WerRegisterRuntimeExceptionModule", "WerUnregisterRuntimeExceptionModule", "WerRegisterMemoryBlock",
			"WerUnregisterMemoryBlock", "WerRegisterFile", "WerUnregisterFile", "WerSetFlags", "WerAddExcludedApplication",
			"WerRemoveExcludedApplication", "WerRegisterCustomMetadata", "WerUnregisterCustomMetadata"})
		registry.add(name, 2, [](ApiCall &call) { call.ret(0); });
	// A report would go nowhere, so none is made: the caller goes on as it does when reporting is turned off.
	registry.add("WerReportCreate", 4, [](ApiCall &call) {
		if (call[3])
			call.write(call[3], std::vector<uint8_t>(call.pointer_width()));
		call.ret(0x80004001U);
	});
	// Binding writes the addresses of a program's imports into its file ahead of time, which only spares the loader work; the loader here
	// resolves every import when it loads the image, so an image left unbound is as good as a bound one (Windows Installer binds the
	// programs a package names in its BindImage table).
	registry.add("BindImage", 3, [](ApiCall &call) { call.ret(1); });
	registry.add("BindImageEx", 5, [](ApiCall &call) { call.ret(1); });
	// The guest's threads take turns on one host thread, so every write is seen by all of them before the call returns.
	registry.add("FlushProcessWriteBuffers", 0, [](ApiCall &) {});
	// UI Automation: no assistive client is listening on this desktop, so providers are never asked for, events go nowhere and every
	// notification succeeds; a window that answers WM_GETOBJECT with a provider gets nothing back.
	registry.add("UiaClientsAreListening", 0, [](ApiCall &call) { call.ret(0); });
	registry.add("UiaReturnRawElementProvider", 4, [](ApiCall &call) { call.ret(0); });
	registry.add("UiaLookupId", 2, [](ApiCall &call) { call.ret(0); });
	for (const auto name : {"UiaRaiseAutomationEvent", "UiaRaiseAutomationPropertyChangedEvent", "UiaRaiseStructureChangedEvent",
			"UiaRaiseNotificationEvent", "UiaRaiseAsyncContentLoadedEvent", "UiaRaiseTextEditTextChangedEvent", "UiaRaiseChangesEvent",
			"UiaRaiseActiveTextPositionChangedEvent", "UiaDisconnectProvider", "UiaDisconnectAllProviders"})
		registry.add(name, 0, [](ApiCall &call) { call.ret(0); });
	// The providers of window frames belong to a client side that is not there: the request is not implemented, as for a system without
	// UI Automation. The objects that stand for "not supported" and "mixed" values come from the shell component; without it they are
	// answered the same way.
	for (const auto name : {"UiaGetReservedNotSupportedValue", "UiaGetReservedMixedAttributeValue", "UiaHostProviderFromHwnd",
			"UiaProviderFromIAccessible"})
		registry.add(name, 0, [name](ApiCall &call) {
			const size_t out = std::string_view(name) == "UiaHostProviderFromHwnd" ? 1 : std::string_view(name) == "UiaProviderFromIAccessible" ? 3 : 0;
			const auto arguments = call.process.api_arguments(out + 1);
			if (arguments[out])
				call.store_pointer(arguments[out], 0);
			call.ret(0x80004001U);
		});
	// The accounts the machine knows: their names, the SIDs they stand for, how each is used and the domain that holds it. The user is the
	// one GetUserName names, in the machine's own domain.
	struct Account {
		std::u16string name, domain;
		std::vector<uint8_t> sid;
		uint32_t use;
	};
	const auto accounts = [&context]() {
		char host[256] = {};
		::gethostname(host, sizeof(host) - 1);
		std::string netbios(host);
		netbios = netbios.substr(0, netbios.find('.'));
		for (auto &character : netbios)
			character = char(std::toupper(static_cast<unsigned char>(character)));
		return std::vector<Account>{{u"Administrators", u"BUILTIN", make_sid(5, {32, 544}), 4}, {u"Users", u"BUILTIN", make_sid(5, {32, 545}), 4},
			{u"Everyone", u"", make_sid(1, {0}), 5}, {u"SYSTEM", u"NT AUTHORITY", make_sid(5, {18}), 5},
			{u"Authenticated Users", u"NT AUTHORITY", make_sid(5, {11}), 5}, {u"LOCAL SERVICE", u"NT AUTHORITY", make_sid(5, {19}), 5},
			{u"NETWORK SERVICE", u"NT AUTHORITY", make_sid(5, {20}), 5}, {u"INTERACTIVE", u"NT AUTHORITY", make_sid(5, {4}), 5},
			{u"NETWORK", u"NT AUTHORITY", make_sid(5, {2}), 5}, {u"CREATOR OWNER", u"", make_sid(3, {0}), 5},
			{u"TrustedInstaller", u"NT SERVICE", make_sid(5, {80, 956008885, 3418522649U, 1831038044, 1853292631, 2271478464U}), 5},
			{u"ALL APPLICATION PACKAGES", u"APPLICATION PACKAGE AUTHORITY", make_sid(15, {2, 1}), 5},
			{context.paths.user_name(), from_utf8(netbios), user_sid(), 1}};
	};
	// Both lookups fill a SID or name and the domain the same way: sizes first, then the text when the buffers hold it.
	const auto answer = [](ApiCall &call, const Account &account, bool by_name) {
		const size_t first = by_name ? account.sid.size() : account.name.size() + 1;
		if (!call[3] || !call[5]) {
			call.fail(87, 0);
			return;
		}
		const uint32_t first_capacity = call.load<uint32_t>(call[3]), domain_capacity = call.load<uint32_t>(call[5]);
		call.store<uint32_t>(call[3], uint32_t(first));
		call.store<uint32_t>(call[5], uint32_t(account.domain.size() + 1));
		if (!call[2] || first_capacity < first || !call[4] || domain_capacity < account.domain.size() + 1) {
			call.fail(122, 0);
			return;
		}
		if (by_name)
			call.write(call[2], account.sid);
		else {
			call.put_wide(call[2], account.name, account.name.size() + 1);
			call.store<uint32_t>(call[3], uint32_t(account.name.size()));
		}
		call.put_wide(call[4], account.domain, account.domain.size() + 1);
		call.store<uint32_t>(call[6], account.use);
		call.store<uint32_t>(call[5], uint32_t(account.domain.size()));
		call.ret(1);
	};
	registry.add("LookupAccountNameW", 7, [accounts, answer](ApiCall &call) {
		auto name = call[1] ? call.wide(call[1], 256) : std::u16string();
		const auto slash = name.find(u'\\');
		if (slash != name.npos)
			name = name.substr(slash + 1);
		const auto known = accounts();
		// No name at all is the user's own account.
		const auto found = std::find_if(known.begin(), known.end(), [&](const Account &account) {
			return name.empty() ? account.use == 1 : equal_fold(account.name, name);
		});
		if (found == known.end()) {
			call.fail(1332, 0);
			return;
		}
		answer(call, *found, true);
	});
	registry.add("LookupAccountSidW", 7, [accounts, answer](ApiCall &call) {
		if (!call[1]) {
			call.fail(87, 0);
			return;
		}
		const auto header = call.read(call[1], 2);
		const auto sid = call.read(call[1], 8 + size_t(header[1]) * 4);
		const auto known = accounts();
		const auto found = std::find_if(known.begin(), known.end(), [&](const Account &account) { return account.sid == sid; });
		if (found == known.end()) {
			call.fail(1332, 0);
			return;
		}
		answer(call, *found, false);
	});
	// The local security authority: a policy handle for the lookups, which translate account names to SIDs from the same accounts.
	registry.add("LsaOpenPolicy", 4, [](ApiCall &call) {
		if (!call[3]) {
			call.ret(0xc000000dU);
			return;
		}
		call.store_pointer(call[3], 0x15a0);
		call.ret(0);
	});
	registry.add("LsaClose", 1, [](ApiCall &call) { call.ret(0); });
	// Granting or removing account rights needs an administrator; the user programs run as is not one, so Windows denies it as here.
	registry.add("LsaAddAccountRights", 4, [](ApiCall &call) { call.ret(0xc0000022U); });
	registry.add("LsaRemoveAccountRights", 5, [](ApiCall &call) { call.ret(0xc0000022U); });
	registry.add("LsaFreeMemory", 1, [&context](ApiCall &call) {
		if (call[0])
			context.allocator.release(call[0]);
		call.ret(0);
	});
	registry.add("LsaNtStatusToWinError", 1, [](ApiCall &call) {
		const uint32_t status = call.u32(0);
		call.ret(status == 0 ? 0 : status == 0xc0000073U ? 1332 : status == 0x107 ? 1332 : status == 0xc0000022U ? 5 : status == 0xc000000dU ? 87 :
			status == 0xc0000017U ? 8 : 317);
	});
	// LSA_REFERENCED_DOMAIN_LIST: its header, the entries, then their names and SIDs, in memory LsaFreeMemory gives back.
	const auto referenced_domains = [&context](ApiCall &call, const std::vector<std::u16string> &domains, const std::vector<std::vector<uint8_t>> &domain_sids) -> uint64_t {
		const size_t width = call.pointer_width(), text_size = width == 8 ? 16 : 8, trust_size = text_size + width;
		size_t domain_bytes = 16 + domains.size() * trust_size;
		for (size_t index = 0; index < domains.size(); ++index)
			domain_bytes += (domains[index].size() + 1) * 2 + domain_sids[index].size();
		const uint64_t domain_block = context.allocator.allocate(domain_bytes, true);
		if (!domain_block)
			return 0;
		const auto pointer_at = [&](uint64_t address, uint64_t value) {
			if (width == 8) call.store<uint64_t>(address, value);
			else call.store<uint32_t>(address, uint32_t(value));
		};
		call.store<uint32_t>(domain_block, uint32_t(domains.size()));
		pointer_at(domain_block + (width == 8 ? 8 : 4), domains.empty() ? 0 : domain_block + 16);
		uint64_t cursor = domain_block + 16 + domains.size() * trust_size;
		for (size_t index = 0; index < domains.size(); ++index) {
			const uint64_t entry = domain_block + 16 + index * trust_size;
			call.store<uint16_t>(entry, uint16_t(domains[index].size() * 2));
			call.store<uint16_t>(entry + 2, uint16_t((domains[index].size() + 1) * 2));
			pointer_at(entry + (width == 8 ? 8 : 4), cursor);
			call.put_wide(cursor, domains[index], domains[index].size() + 1);
			cursor += (domains[index].size() + 1) * 2;
			pointer_at(entry + text_size, cursor);
			call.write(cursor, domain_sids[index]);
			cursor += domain_sids[index].size();
		}
		return domain_block;
	};
	// The domain's SID is the account's without its last part.
	const auto domain_sid_of = [](std::vector<uint8_t> sid) {
		if (sid.size() > 8 && sid[1] > 0) {
			sid[1] = uint8_t(sid[1] - 1);
			sid.resize(sid.size() - 4);
		}
		return sid;
	};
	// LsaLookupSids(policy, count, sids, domains, names): LSA_TRANSLATED_NAME for each SID and the domains they belong to. An unknown SID is
	// reported as such, with no name.
	registry.add("LsaLookupSids", 5, [&context, accounts, referenced_domains, domain_sid_of](ApiCall &call) {
		const uint32_t count = call.u32(1);
		if (!call[2] || !call[3] || !call[4] || !count || count > 20480) {
			call.ret(0xc000000dU);
			return;
		}
		const size_t width = call.pointer_width(), name_at = width == 8 ? 8 : 4, index_at = name_at + (width == 8 ? 16 : 8), translated_size = width == 8 ? 32 : 16;
		const auto known = accounts();
		std::vector<const Account *> found(count, nullptr);
		std::vector<std::u16string> domains;
		std::vector<std::vector<uint8_t>> domain_sids;
		std::vector<int32_t> domain_of(count, -1);
		size_t name_bytes = count * translated_size;
		for (uint32_t index = 0; index < count; ++index) {
			const uint64_t sid_at = width == 8 ? call.load<uint64_t>(call[2] + index * 8ULL) : call.load<uint32_t>(call[2] + index * 4ULL);
			if (!sid_at)
				continue;
			const auto sid = call.read(sid_at, 8 + size_t(call.read(sid_at, 2)[1]) * 4);
			const auto match = std::find_if(known.begin(), known.end(), [&](const Account &account) { return account.sid == sid; });
			if (match == known.end())
				continue;
			found[index] = &*match;
			name_bytes += (match->name.size() + 1) * 2;
			if (match->domain.empty())
				continue;
			const auto known_domain = std::find_if(domains.begin(), domains.end(), [&](const auto &domain) { return equal_fold(domain, match->domain); });
			domain_of[index] = int32_t(known_domain - domains.begin());
			if (known_domain == domains.end()) {
				domains.push_back(match->domain);
				domain_sids.push_back(domain_sid_of(match->sid));
			}
		}
		const uint64_t domain_block = referenced_domains(call, domains, domain_sids), name_block = context.allocator.allocate(name_bytes, true);
		if (!domain_block || !name_block) {
			if (domain_block) context.allocator.release(domain_block);
			if (name_block) context.allocator.release(name_block);
			call.ret(0xc0000017U);
			return;
		}
		uint64_t cursor = name_block + count * translated_size;
		uint32_t mapped = 0;
		for (uint32_t index = 0; index < count; ++index) {
			const uint64_t entry = name_block + index * translated_size;
			if (!found[index]) {
				call.store<uint32_t>(entry, 8);
				call.store<int32_t>(entry + index_at, -1);
				continue;
			}
			++mapped;
			call.store<uint32_t>(entry, found[index]->use);
			call.store<uint16_t>(entry + name_at, uint16_t(found[index]->name.size() * 2));
			call.store<uint16_t>(entry + name_at + 2, uint16_t((found[index]->name.size() + 1) * 2));
			call.store_pointer(entry + name_at + (width == 8 ? 8 : 4), cursor);
			call.put_wide(cursor, found[index]->name, found[index]->name.size() + 1);
			cursor += (found[index]->name.size() + 1) * 2;
			call.store<int32_t>(entry + index_at, domain_of[index]);
		}
		call.store_pointer(call[3], domain_block);
		call.store_pointer(call[4], name_block);
		call.ret(mapped == count ? 0 : mapped ? 0x107 : 0xc0000073U);
	});
	// LsaLookupNames2(policy, flags, count, names, domains, sids): LSA_TRANSLATED_SID2 for each name, "account" or "domain\account", and
	// the LSA_REFERENCED_DOMAIN_LIST of the domains they belong to, each in memory LsaFreeMemory gives back. STATUS_SOME_NOT_MAPPED or
	// STATUS_NONE_MAPPED when names are not known.
	registry.add("LsaLookupNames2", 6, [&context, accounts, referenced_domains, domain_sid_of](ApiCall &call) {
		const uint32_t count = call.u32(2);
		if (!call[3] || !call[4] || !call[5] || !count || count > 1000) {
			call.ret(0xc000000dU);
			return;
		}
		const size_t width = call.pointer_width(), text_size = width == 8 ? 16 : 8, translated_size = width == 8 ? 24 : 16;
		const auto known = accounts();
		std::vector<const Account *> found(count, nullptr);
		std::vector<std::u16string> domains;
		std::vector<std::vector<uint8_t>> domain_sids;
		std::vector<int32_t> domain_of(count, -1);
		for (uint32_t index = 0; index < count; ++index) {
			const uint64_t entry = call[3] + index * uint64_t(text_size);
			const uint16_t length = call.load<uint16_t>(entry);
			const uint64_t buffer = width == 8 ? call.load<uint64_t>(entry + 8) : call.load<uint32_t>(entry + 4);
			std::u16string name;
			if (buffer && length) {
				const auto bytes = call.read(buffer, length & ~1U);
				for (size_t at = 0; at + 1 < bytes.size(); at += 2)
					name.push_back(char16_t(bytes[at] | bytes[at + 1] << 8));
			}
			const auto slash = name.find(u'\\');
			const auto account_name = slash == name.npos ? name : name.substr(slash + 1);
			const auto match = std::find_if(known.begin(), known.end(), [&](const Account &account) {
				return equal_fold(account.name, account_name) && (slash == name.npos || equal_fold(account.domain, name.substr(0, slash)));
			});
			if (match == known.end())
				continue;
			found[index] = &*match;
			if (match->domain.empty())
				continue;
			const auto known_domain = std::find_if(domains.begin(), domains.end(), [&](const auto &domain) { return equal_fold(domain, match->domain); });
			domain_of[index] = int32_t(known_domain - domains.begin());
			if (known_domain == domains.end()) {
				domains.push_back(match->domain);
				domain_sids.push_back(domain_sid_of(match->sid));
			}
		}
		size_t sid_bytes = count * translated_size;
		for (const auto *account : found)
			if (account)
				sid_bytes += account->sid.size();
		const uint64_t domain_block = referenced_domains(call, domains, domain_sids), sid_block = context.allocator.allocate(sid_bytes, true);
		if (!domain_block || !sid_block) {
			if (domain_block) context.allocator.release(domain_block);
			if (sid_block) context.allocator.release(sid_block);
			call.ret(0xc0000017U);
			return;
		}
		const auto pointer_at = [&](uint64_t address, uint64_t value) {
			if (width == 8) call.store<uint64_t>(address, value);
			else call.store<uint32_t>(address, uint32_t(value));
		};
		uint64_t cursor = sid_block + count * translated_size;
		uint32_t mapped = 0;
		for (uint32_t index = 0; index < count; ++index) {
			const uint64_t entry = sid_block + index * translated_size;
			const size_t after_use = width == 8 ? 8 : 4;
			if (!found[index]) {
				call.store<uint32_t>(entry, 8);
				call.store<int32_t>(entry + after_use + width, -1);
				continue;
			}
			++mapped;
			call.store<uint32_t>(entry, found[index]->use);
			pointer_at(entry + after_use, cursor);
			call.write(cursor, found[index]->sid);
			cursor += found[index]->sid.size();
			call.store<int32_t>(entry + after_use + width, domain_of[index]);
		}
		pointer_at(call[4], domain_block);
		pointer_at(call[5], sid_block);
		call.ret(mapped == count ? 0 : mapped ? 0x107 : 0xc0000073U);
	});
	// Session change messages are never sent: the registration succeeds and nothing arrives.
	registry.add("WTSRegisterSessionNotification", 2, [](ApiCall &call) { call.ret(1); });
	registry.add("WTSUnRegisterSessionNotification", 1, [](ApiCall &call) { call.ret(1); });
	registry.add("WTSRegisterSessionNotificationEx", 3, [](ApiCall &call) { call.ret(1); });
	registry.add("WTSUnRegisterSessionNotificationEx", 2, [](ApiCall &call) { call.ret(1); });
	// The credential store is empty: enumerating and reading find nothing.
	for (const auto name : {"CredEnumerateW", "CredEnumerateA"})
		registry.add(name, 4, [](ApiCall &call) {
			if (!call[2] || !call[3]) {
				call.fail(87);
				return;
			}
			call.store<uint32_t>(call[2], 0);
			call.store_pointer(call[3], 0);
			call.fail(1168);
		});
	for (const auto name : {"CredReadW", "CredReadA"})
		registry.add(name, 4, [](ApiCall &call) {
			if (!call[0] || !call[3]) {
				call.fail(87);
				return;
			}
			call.store_pointer(call[3], 0);
			call.fail(1168);
		});
	// No pointer devices other than the mouse are present.
	registry.add("RegisterPointerDeviceNotifications", 2, [](ApiCall &call) { call.ret(1); });
	registry.add("GetPointerDevices", 2, [](ApiCall &call) {
		if (!call[0]) {
			call.fail(error_invalid_parameter, 0);
			return;
		}
		call.store<uint32_t>(call[0], 0);
		call.ret(1);
	});
	// A URL is accepted as typed when it already names a scheme; otherwise the usual prefix is added.
	registry.add("UrlFixupW", 3, [](ApiCall &call) {
		auto url = call[0] ? call.wide(call[0], 2084) : std::u16string();
		if (url.find(u"://") == url.npos && !url.empty())
			url.insert(0, url.starts_with(u"ftp.") ? u"ftp://" : u"http://");
		if (!call[1] || url.size() >= call.u32(2)) {
			call.ret(0x80070057U);
			return;
		}
		call.put_wide(call[1], url, call.u32(2));
		call.ret(0);
	});
	// No name-space provider is installed, so a service lookup has nothing to search.
	registry.add("WSALookupServiceBeginW", 3, [](ApiCall &call) { call.fail(wsaservice_not_found, UINT64_MAX); });
	registry.add("WSALookupServiceBeginA", 3, [](ApiCall &call) { call.fail(wsaservice_not_found, UINT64_MAX); });
	registry.add("WSALookupServiceNextW", 4, [](ApiCall &call) { call.fail(wsa_invalid_handle, UINT64_MAX); });
	registry.add("WSALookupServiceNextA", 4, [](ApiCall &call) { call.fail(wsa_invalid_handle, UINT64_MAX); });
	registry.add("WSALookupServiceEnd", 1, [](ApiCall &call) { call.fail(wsa_invalid_handle, UINT64_MAX); });
}

}
