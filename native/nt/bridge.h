#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <vector>

namespace raven {

// A host bridge: a named pipe that a Linux helper the system installed serves, not a program of the prefix. The prefix's sandbox.conf
// declares one with "bridge ID", or "bridge ID<tab>PIPE" when its pipe has a name of its own, and "bridge-off" with the same forms keeps
// the name without a route. A declared pipe belongs to the bridge in that prefix: no program of the prefix serves it, and an open that no
// helper takes fails, whatever the reason. Every name the prefix does not declare stays an ordinary pipe of the prefix.
//
// The helper of bridge ID is named by the manifest /usr/share/raven/bridges/ID.conf, in lines "key = value": "helper = /absolute/path",
// and "pipe = NAME" when the pipe is not ID. The manifest, the helper and each folder above them must belong to root, and only root may
// write them; a symbolic link on the way, a key given twice or an unknown key leaves the bridge without a route. Each open starts the
// helper with one end of a new socket pair as descriptor 3 and the launch it serves in RAVEN_BRIDGE_PREFIX and RAVEN_BRIDGE_SESSION.
struct BridgePolicy {
	struct Route {
		std::string id, helper_path;
		// The helper, opened when the policy was read: it runs from this descriptor, whatever its path leads to later.
		int helper = -1;
	};
	// Every declared pipe name, in order, routed or not.
	std::vector<std::string> reserved;
	std::map<std::string, Route, std::less<>> routes;
};

// An ID or a pipe name a bridge can have: a lowercase letter or a digit, then up to 63 lowercase letters, digits, "_" and "-".
bool bridge_token(std::string_view text);
// Reads the prefix's sandbox.conf afresh; with `routed`, also the manifest and the helper of each declared bridge.
BridgePolicy read_bridge_policy(const std::filesystem::path &prefix, bool routed);
// Starts the helper of a route with `end` as its descriptor 3, /dev/null as its input and output, its error output kept, no other
// descriptor, "/" as its folder and a fixed environment; its process id, or -1.
pid_t start_bridge_helper(const BridgePolicy::Route &route, int end, const std::filesystem::path &prefix, const std::string &session);

}
