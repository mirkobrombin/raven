#include "completion_port.h"
#include "host_resolver.h"
#include "kernel_context.h"
#include "sandbox.h"
#include "text.h"
#include "winsock_socket.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <map>
#include <netdb.h>
#include <netinet/in.h>
#include <optional>
#include <poll.h>
#include <sys/eventfd.h>
#include <thread>
#include <tuple>
#include <utility>

// Winsock's lookups that answer with a window message, the calls that connect or join in one step, and sockets shared with other processes.

namespace raven {

namespace {

constexpr uint32_t wsaebadf = 10009, wsaefault = 10014, wsaeinval = 10022, wsaealready = 10037, wsaenotsock = 10038, wsaenoprotoopt = 10042,
	wsaeopnotsupp = 10045, wsaenetunreach = 10051, wsaenobufs = 10055, wsano_data = 11004;

// A HOSTENT, SERVENT or PROTOENT with everything it points at behind it, laid out for the address it is going to.
class Record {
public:
	Record(uint64_t address, size_t width, size_t size) : address(address), width(width), bytes(size, 0) {}
	void number(size_t at, uint16_t value) { std::memcpy(bytes.data() + at, &value, 2); }
	void point(size_t at, size_t target)
	{
		const uint64_t value = address + target;
		std::memcpy(bytes.data() + at, &value, width);
	}
	size_t add(const void *data, size_t size)
	{
		const size_t at = bytes.size();
		bytes.insert(bytes.end(), static_cast<const uint8_t *>(data), static_cast<const uint8_t *>(data) + size);
		return at;
	}
	size_t text(const std::string &value) { return add(value.c_str(), value.size() + 1); }
	// A list of so many pointers, all null until they are set.
	size_t list(size_t count)
	{
		bytes.resize((bytes.size() + width - 1) / width * width);
		const size_t at = bytes.size();
		bytes.resize(at + count * width, 0);
		return at;
	}

	uint64_t address;
	size_t width;
	std::vector<uint8_t> bytes;
};

std::vector<uint8_t> host_record(const ResolvedHost &host, uint64_t address, size_t width)
{
	Record record(address, width, width == 4 ? 16 : 32);
	record.point(width, record.list(1));
	const size_t list = record.list(host.addresses.size() + 1);
	record.point(width == 4 ? 12 : 24, list);
	record.number(2 * width, AF_INET);
	record.number(2 * width + 2, 4);
	for (size_t at = 0; at < host.addresses.size(); ++at)
		record.point(list + at * width, record.add(&host.addresses[at], 4));
	record.point(0, record.text(host.name));
	return record.bytes;
}

// The 64-bit SERVENT has the protocol before the port.
std::vector<uint8_t> service_record(const servent &entry, uint64_t address, size_t width)
{
	Record record(address, width, width == 4 ? 16 : 32);
	record.point(width, record.list(1));
	record.number(width == 4 ? 8 : 24, uint16_t(entry.s_port));
	record.point(width == 4 ? 12 : 16, record.text(entry.s_proto));
	record.point(0, record.text(entry.s_name));
	return record.bytes;
}

std::vector<uint8_t> protocol_record(const protoent &entry, uint64_t address, size_t width)
{
	Record record(address, width, width == 4 ? 12 : 24);
	record.point(width, record.list(1));
	record.number(2 * width, uint16_t(entry.p_proto));
	record.point(0, record.text(entry.p_name));
	return record.bytes;
}
