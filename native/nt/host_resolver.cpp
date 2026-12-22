#include "host_resolver.h"
#include "network_tables.h"
#include "sandbox.h"

#include <arpa/inet.h>
#include <cstring>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

namespace raven {

ResolvedHost resolve_host(const std::string &text)
{
	char own[256] = {};
	::gethostname(own, sizeof own - 1);
	const std::string name = text.empty() ? own : text;
	addrinfo hints{}, *found = nullptr;
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_flags = AI_CANONNAME;
	// Without the network only the computer's own names and addresses written as numbers resolve, as for getaddrinfo.
	if (!sandbox().network() && name != "localhost" && name != own)
		hints.ai_flags |= AI_NUMERICHOST;
	ResolvedHost result{name, {}, 0};
	if (const int status = ::getaddrinfo(name.c_str(), nullptr, &hints, &found)) {
		// The computer's own name resolves even when the host's files do not list it.
		if (name != own) {
			result.error = status == EAI_AGAIN ? 11002 : 11001;
			return result;
		}
		for (const auto &entry : host_addresses(windows_inet))
			if (entry.address[0] != 127) {
				uint32_t address;
				std::memcpy(&address, entry.address.data(), 4);
				result.addresses.push_back(address);
			}
		if (result.addresses.empty())
			result.addresses.push_back(htonl(INADDR_LOOPBACK));
		return result;
	}
	if (found->ai_canonname)
		result.name = found->ai_canonname;
	for (const auto *entry = found; entry; entry = entry->ai_next)
		result.addresses.push_back(reinterpret_cast<const sockaddr_in *>(entry->ai_addr)->sin_addr.s_addr);
	::freeaddrinfo(found);
	return result;
}

ResolvedHost resolve_address(uint32_t value)
{
	sockaddr_in address{};
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = value;
	char name[1025] = {};
	const bool local = (ntohl(value) >> 24) == 127;
	if ((!sandbox().network() && !local) ||
		::getnameinfo(reinterpret_cast<const sockaddr *>(&address), sizeof address, name, sizeof name, nullptr, 0, NI_NAMEREQD))
		return {{}, {}, 11001};
	return {name, {value}, 0};
}

}
