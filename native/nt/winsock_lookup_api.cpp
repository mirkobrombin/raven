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

// A lookup under way on a host thread, which signals the descriptor when the answer is there.
struct Lookup {
	Lookup() : done(::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) {}
	Lookup(const Lookup &) = delete;
	Lookup &operator=(const Lookup &) = delete;
	~Lookup() { ::close(done); }
	const int done;
	ResolvedHost host;
	bool cancelled = false;
};

// The requests that have not posted their message yet, and the last number given out.
struct Requests {
	std::map<uint32_t, std::shared_ptr<Lookup>> pending;
	uint32_t last = 0;
};

}

void register_winsock_lookup_api(ApiRegistry &registry, KernelContext &context)
{
	auto &objects = context.objects;
	const auto requests = std::make_shared<Requests>();
	struct Target {
		uint64_t window;
		uint32_t message;
		uint64_t buffer;
		uint32_t size;
	};
	// The answer goes into the program's buffer and the message tells the request, the bytes the answer takes and the error.
	const auto deliver = [&context](uint32_t request, const Target &target, uint32_t error, const std::vector<uint8_t> &answer) {
		if (!error && answer.size() > target.size)
			error = wsaenobufs;
		if (!error)
			context.process.write_memory(target.buffer, answer);
		if (context.post_window_message)
			context.post_window_message(target.window, target.message, request, uint64_t(error) << 16 | (answer.size() & 0xffff));
	};
	const auto look_up = [&context, requests, deliver](ApiCall &call, const Target &target, std::function<ResolvedHost()> resolve) {
		const auto lookup = std::make_shared<Lookup>();
		if (lookup->done < 0) {
			call.fail(wsaenobufs);
			return;
		}
		const uint32_t request = ++requests->last;
		requests->pending[request] = lookup;
		std::thread([lookup, resolve = std::move(resolve)] {
			lookup->host = resolve();
			::eventfd_write(lookup->done, 1);
		}).detach();
		context.reactor->add([requests, lookup, request, target, deliver, width = call.pointer_width()] {
			eventfd_t value;
			if (!lookup->cancelled && ::eventfd_read(lookup->done, &value))
				return false;
			requests->pending.erase(request);
			if (!lookup->cancelled)
				deliver(request, target, lookup->host.error, lookup->host.error ? std::vector<uint8_t>() : host_record(lookup->host, target.buffer, width));
			return true;
		}, lookup->done, POLLIN);
		call.ret(request);
	};
	registry.add("WSAAsyncGetHostByName", 5, [look_up](ApiCall &call) {
		look_up(call, {call[0], call.u32(1), call[3], call.u32(4)}, [name = call[2] ? call.narrow(call[2], 1025) : std::string()] { return resolve_host(name); });
	});
	registry.add("WSAAsyncGetHostByAddr", 7, [look_up](ApiCall &call) {
		if (!call[2] || call.i32(3) != 4 || call.i32(4) != AF_INET) {
			call.fail(wsaeinval);
			return;
		}
		look_up(call, {call[0], call.u32(1), call[5], call.u32(6)}, [address = call.load<uint32_t>(call[2])] { return resolve_address(address); });
	});
	// The databases of services and protocols are files of the host: the answer is there at once, and its message follows the call.
	const auto answer = [requests, deliver](ApiCall &call, const Target &target, const std::optional<std::vector<uint8_t>> &record) {
		const uint32_t request = ++requests->last;
		deliver(request, target, record ? 0 : wsano_data, record.value_or(std::vector<uint8_t>()));
		call.ret(request);
	};
	for (const bool by_name : {true, false}) {
		registry.add(by_name ? "WSAAsyncGetServByName" : "WSAAsyncGetServByPort", 6, [answer, by_name](ApiCall &call) {
			const auto protocol = call[3] ? call.narrow(call[3], 32) : std::string();
			const auto *wanted = call[3] ? protocol.c_str() : nullptr;
			servent entry{}, *found = nullptr;
			std::array<char, 1024> buffer{};
			if (by_name)
				getservbyname_r(call.narrow(call[2], 256).c_str(), wanted, &entry, buffer.data(), buffer.size(), &found);
			else
				getservbyport_r(int(uint16_t(call.u32(2))), wanted, &entry, buffer.data(), buffer.size(), &found);
			answer(call, {call[0], call.u32(1), call[4], call.u32(5)}, found ? std::optional(service_record(*found, call[4], call.pointer_width())) : std::nullopt);
		});
		registry.add(by_name ? "WSAAsyncGetProtoByName" : "WSAAsyncGetProtoByNumber", 5, [answer, by_name](ApiCall &call) {
			protoent entry{}, *found = nullptr;
			std::array<char, 1024> buffer{};
			if (by_name)
				getprotobyname_r(call.narrow(call[2], 256).c_str(), &entry, buffer.data(), buffer.size(), &found);
			else
				getprotobynumber_r(call.i32(2), &entry, buffer.data(), buffer.size(), &found);
			answer(call, {call[0], call.u32(1), call[3], call.u32(4)}, found ? std::optional(protocol_record(*found, call[3], call.pointer_width())) : std::nullopt);
		});
	}
	registry.add("WSACancelAsyncRequest", 1, [requests](ApiCall &call) {
		const auto found = requests->pending.find(call.u32(0));
		if (found == requests->pending.end()) {
			call.fail(call.u32(0) && call.u32(0) <= requests->last ? wsaealready : wsaeinval, UINT64_MAX);
			return;
		}
		found->second->cancelled = true;
		requests->pending.erase(found);
		call.ret(0);
	});

	// ---- connecting by name ----
	// The names of both ends of a new connection, for a program that gave room for them: the size and the address of each.
	const auto tell_names = [&registry](ApiCall &call, size_t first) {
		for (const auto &[name, at] : {std::pair{"getsockname", first}, std::pair{"getpeername", first + 2}})
			if (call[at] && call[at + 1]) {
				auto ask = call.with({call[0], call[at + 1], call[at]});
				registry.handler(name)(ask);
			}
	};
	// WSAConnectByName(socket, node, service, local size, local, remote size, remote, time-out, reserved): each address of the name is
	// tried until one answers. A socket of IPv6 takes the addresses of IPv4 in their mapped form.
	const auto connect_by_name = [&registry, &objects, tell_names](ApiCall &call, bool wide) {
		const auto socket = objects.object_as<SocketObject>(call[0]);
		if (!socket || !call[1] || !call[2]) {
			call.fail(socket ? wsaeinval : wsaenotsock);
			return;
		}
		const auto text = [&](uint64_t address) { return wide ? to_utf8(call.wide(address, 1025)) : call.narrow(address, 1025); };
		sockaddr_storage own{};
		socklen_t size = sizeof own;
		::getsockname(socket->descriptor, reinterpret_cast<sockaddr *>(&own), &size);
		addrinfo hints{}, *found = nullptr;
		hints.ai_family = own.ss_family;
		hints.ai_socktype = socket->type & 0xf;
		hints.ai_flags = own.ss_family == AF_INET6 ? AI_V4MAPPED | AI_ALL : 0;
		if (!sandbox().network() && text(call[1]) != "localhost")
			hints.ai_flags |= AI_NUMERICHOST;
		if (const int status = ::getaddrinfo(text(call[1]).c_str(), text(call[2]).c_str(), &hints, &found)) {
			call.fail(status == EAI_AGAIN ? 11002 : status == EAI_SERVICE ? 10109 : 11001);
			return;
		}
		uint32_t error = wsaenetunreach;
		bool connected = false;
		for (const auto *entry = found; entry && !connected; entry = entry->ai_next) {
			std::vector<uint8_t> address(reinterpret_cast<const uint8_t *>(entry->ai_addr), reinterpret_cast<const uint8_t *>(entry->ai_addr) + entry->ai_addrlen);
			if (entry->ai_family == AF_INET6)
				address[0] = 23;
			auto lender = call.with({});
			const uint64_t name = lender.lend(std::move(address));
			auto attempt = lender.with({call[0], name, entry->ai_addrlen});
			registry.handler("connect")(attempt);
			connected = attempt.result == 0;
			error = connected ? 0 : call.last_error();
		}
		::freeaddrinfo(found);
		if (!connected) {
			call.fail(error);
			return;
		}
		tell_names(call, 3);
		call.ret(1);
	};
	registry.add("WSAConnectByNameW", 9, [connect_by_name](ApiCall &call) { connect_by_name(call, true); });
	registry.add("WSAConnectByNameA", 9, [connect_by_name](ApiCall &call) { connect_by_name(call, false); });
	// WSAConnectByList(socket, addresses, local size, local, remote size, remote, time-out, reserved): the first address of the list that
	// answers.
	registry.add("WSAConnectByList", 8, [&registry, &objects, tell_names](ApiCall &call) {
		if (!objects.object_as<SocketObject>(call[0]) || !call[1]) {
			call.fail(call[1] ? wsaenotsock : wsaeinval);
			return;
		}
		const size_t width = call.pointer_width();
		const uint32_t count = std::min<uint32_t>(call.load<uint32_t>(call[1]), 1024);
		uint32_t error = wsaeinval;
		for (uint32_t index = 0; index < count && error; ++index) {
			const uint64_t entry = call[1] + width * (1 + 2 * index);
			auto attempt = call.with({call[0], call.load_pointer(entry), call.load<uint32_t>(entry + width)});
			registry.handler("connect")(attempt);
			error = attempt.result ? call.last_error() : 0;
		}
		if (error) {
			call.fail(error);
			return;
		}
		tell_names(call, 2);
		call.ret(1);
	});

	// WSAJoinLeaf(socket, address, size, caller data, callee data, two qualities of service, flags) makes a datagram socket a member of a
	// multicast group; the socket itself stands for the leaf.
	registry.add("WSAJoinLeaf", 8, [&objects](ApiCall &call) {
		const auto socket = objects.object_as<SocketObject>(call[0]);
		if (!socket || !call[1] || call.i32(2) < 16) {
			call.fail(socket ? wsaefault : wsaenotsock, UINT64_MAX);
			return;
		}
		const auto address = call.read(call[1], std::min<size_t>(call.u32(2), 28));
		int status = -1;
		errno = EAFNOSUPPORT;
		if (address[0] == AF_INET) {
			ip_mreqn group{};
			std::memcpy(&group.imr_multiaddr, address.data() + 4, 4);
			status = ::setsockopt(socket->descriptor, IPPROTO_IP, IP_ADD_MEMBERSHIP, &group, sizeof group);
		} else if (address[0] == 23 && address.size() == 28) {
			ipv6_mreq group{};
			std::memcpy(&group.ipv6mr_multiaddr, address.data() + 8, 16);
			std::memcpy(&group.ipv6mr_interface, address.data() + 24, 4);
			status = ::setsockopt(socket->descriptor, IPPROTO_IPV6, IPV6_ADD_MEMBERSHIP, &group, sizeof group);
		}
		if (status)
			call.fail(errno == ENOPROTOOPT ? wsaenoprotoopt : errno == EADDRINUSE ? 10048 : errno == ENODEV ? wsaenetunreach : wsaeinval, UINT64_MAX);
		else
			call.ret(call[0]);
	});
	// TCP carries no data with a disconnection: these are shutdown for one direction.
	for (const auto &[name, direction] : {std::pair{"WSASendDisconnect", 1}, std::pair{"WSARecvDisconnect", 0}})
		registry.add(name, 2, [&registry, direction = uint64_t(direction)](ApiCall &call) {
			auto plain = call.with({call[0], direction});
			registry.handler("shutdown")(plain);
			call.ret(plain.result);
		});

	// ---- sharing ----
	// WSADuplicateSocket(socket, process, info): the socket gets a handle in the process, and the structure, given to WSASocket there,
	// names it.
	for (const bool wide : {true, false})
		registry.add(wide ? "WSADuplicateSocketW" : "WSADuplicateSocketA", 3, [&registry, &objects, wide](ApiCall &call) {
			const auto socket = objects.object_as<SocketObject>(call[0]);
			if (!socket || !call[2]) {
				call.fail(socket ? wsaefault : wsaenotsock, UINT64_MAX);
				return;
			}
			int family = AF_INET, protocol = 0;
			socklen_t size = sizeof family;
			::getsockopt(socket->descriptor, SOL_SOCKET, SO_DOMAIN, &family, &size);
			size = sizeof protocol;
			::getsockopt(socket->descriptor, SOL_SOCKET, SO_PROTOCOL, &protocol, &size);
			auto open = call.with({0x40, 0, call.u32(1)});
			registry.handler("OpenProcess")(open);
			if (!open.result) {
				call.fail(wsaeinval, UINT64_MAX);
				return;
			}
			auto slot = call.with({});
			const uint64_t value = slot.lend(std::vector<uint8_t>(8, 0));
			auto duplicate = slot.with({UINT64_MAX, call[0], open.result, value, 0, 0, 2});
			registry.handler("DuplicateHandle")(duplicate);
			objects.close(open.result);
			if (!duplicate.result) {
				call.fail(wsaebadf, UINT64_MAX);
				return;
			}
			std::vector<uint8_t> info(wide ? 628 : 372, 0);
			const auto put = [&info](size_t at, uint32_t number) { std::memcpy(info.data() + at, &number, 4); };
			put(40, 1);
			put(72, 2);
			put(76, family == AF_INET6 ? 23 : uint32_t(family));
			put(80, family == AF_INET6 ? 28 : 16);
			put(84, family == AF_INET6 ? 28 : 16);
			put(88, uint32_t(socket->type & 0xf));
			put(92, uint32_t(protocol));
			put(112, duplicate.load<uint32_t>(value));
			call.write(call[2], info);
			call.ret(0);
		});

	registry.add("GetHostNameW", 2, [](ApiCall &call) {
		char own[256] = {};
		::gethostname(own, sizeof own - 1);
		const std::string_view name(own);
		if (!call[0] || call.u32(1) <= name.size()) {
			call.fail(wsaefault, UINT64_MAX);
			return;
		}
		call.put_wide(call[0], std::u16string(name.begin(), name.end()), call.u32(1));
		call.ret(0);
	});
	// The hook of Winsock 1.1 that ran while a call blocked: it is kept for the program to find again, and no call blocks the others here.
	const auto hook = std::make_shared<uint64_t>(0);
	registry.add("WSASetBlockingHook", 1, [hook](ApiCall &call) { call.ret(std::exchange(*hook, call[0])); });
	registry.add("WSAUnhookBlockingHook", 0, [hook](ApiCall &call) {
		*hook = 0;
		call.ret(0);
	});
	registry.add("WSAIsBlocking", 0, [](ApiCall &call) { call.ret(0); });
	registry.add("WSACancelBlockingCall", 0, [](ApiCall &call) { call.fail(wsaeinval, UINT64_MAX); });
	registry.add("WSAGetQOSByName", 3, [](ApiCall &call) { call.fail(wsaeopnotsupp); });
	registry.add("WSApSetPostRoutine", 1, [](ApiCall &call) { call.ret(0); });
	registry.add("WPUCompleteOverlappedRequest", 5, [](ApiCall &call) { call.fail(wsaeinval, UINT64_MAX); });
}

}
