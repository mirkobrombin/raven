#include "argument_cursor.h"
#include "child_process.h"
#include "http_server.h"
#include "pipe.h"
#include "registry.h"
#include "text.h"
#include "threads.h"

#include <algorithm>
#include <cstring>
#include <netinet/in.h>
#include <unistd.h>

namespace raven {

namespace {

using namespace http;

constexpr uint64_t machine_root = 0x80000002ULL;
constexpr uint32_t receive_copies_body = 1, more_body = 1, send_disconnects = 1, send_more = 2, status_pending = 0x103;

// A structure of the program's width and the data it points to, put together here and written whole.
class Block {
public:
	Block(uint64_t address, size_t width, size_t size) : address(address), width(width), bytes(size) {}
	template<typename T> void put(T value) { place(&value, sizeof value, sizeof value); }
	void pointer(uint64_t value) { place(&value, width, width); }
	// Data after everything there is, by its address in the program.
	uint64_t data(const void *from, size_t size, size_t alignment = 1)
	{
		bytes.resize((bytes.size() + alignment - 1) / alignment * alignment);
		const auto where = address + bytes.size();
		bytes.insert(bytes.end(), static_cast<const uint8_t *>(from), static_cast<const uint8_t *>(from) + size);
		return where;
	}
	uint64_t text(std::string_view text)
	{
		const auto where = data(text.data(), text.size());
		bytes.push_back(0);
		return where;
	}
	uint64_t text(std::u16string_view text)
	{
		const char16_t end = 0;
		const auto where = data(text.data(), text.size() * 2, 2);
		data(&end, 2);
		return where;
	}

	const uint64_t address;
	const size_t width;
	std::vector<uint8_t> bytes;
	size_t at = 0;

private:
	void place(const void *value, size_t size, size_t alignment)
	{
		at = (at + alignment - 1) / alignment * alignment;
		std::memcpy(bytes.data() + at, value, size);
		at += size;
	}
};

// HTTP_REQUEST_V1 ends where its 64-bit members let it, and the second version adds two members.
size_t request_size(size_t width, bool second)
{
	return width == 8 ? (second ? 864 : 848) : second ? 472 : 464;
}

uint64_t socket_address(Block &block, const sockaddr_storage &address)
{
	constexpr uint16_t windows_inet6 = 23;
	std::vector<uint8_t> bytes(address.ss_family == AF_INET6 ? sizeof(sockaddr_in6) : sizeof(sockaddr_in));
	std::memcpy(bytes.data(), &address, bytes.size());
	const uint16_t family = address.ss_family == AF_INET6 ? windows_inet6 : uint16_t(AF_INET);
	std::memcpy(bytes.data(), &family, sizeof family);
	return block.data(bytes.data(), bytes.size(), 8);
}

// The host a request names with its port, which stands in the whole address in any case.
std::u16string whole_host(const Request &request)
{
	auto host = request.host;
	const auto colon = host.rfind(u':');
	if (colon == host.npos || host.find(u']', colon) != host.npos) {
		const auto &local = request.connection->local;
		const auto port = ntohs(local.ss_family == AF_INET6 ? reinterpret_cast<const sockaddr_in6 &>(local).sin6_port : reinterpret_cast<const sockaddr_in &>(local).sin_port);
		host += u':';
		host += from_utf8(std::to_string(port));
	}
	return host;
}
