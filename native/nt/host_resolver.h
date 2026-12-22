#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace raven {

// What the host resolver knows of a computer: its canonical name and IPv4 addresses in network order, or the Winsock error.
struct ResolvedHost {
	std::string name;
	std::vector<uint32_t> addresses;
	uint32_t error = 0;
};

// Both wait for the resolver. No name leaves the computer when the sandbox has no network; an empty one asks for the computer's own.
ResolvedHost resolve_host(const std::string &name);
ResolvedHost resolve_address(uint32_t address);

}
