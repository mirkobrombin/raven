#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <utility>
#include <vector>

namespace raven {

// A host made ready before the program it will run is known. What a start does for any program (loading the system's libraries, reading the
// registry, parsing the runtime's own components) takes as long as many small programs run, and an installer starts them one after another,
// or each inside the one before. The first process of a tree that starts another leaves this host beside it: it prepares that common part
// once, and each later start of the tree is a fork of it, which goes on as the runtime started with those arguments would. Every process of
// the tree holds the channel its starts are asked on, and the host ends with the last of them, or after a while without starts. It lives
// inside the confinement of the process that made it, as an ordinary child would. RAVEN_WARM=0 turns it off.

inline constexpr std::string_view prepared_host_mode = "--prepared-host", prepared_host_option = "--prepared-host-fd=";

// A start a prepared host made: a descriptor of the process, and where its wait status comes once it ended.
struct PreparedStart {
	pid_t process = -1;
	int descriptor = -1, news = -1;
};

// Lets this process leave prepared hosts: they run its own executable, which must be the runtime.
void allow_prepared_host();
// Leaves a prepared host beside this process when the tree has none yet; true when this call made it, so it is not ready at once.
bool keep_prepared_host(bool wide);
// A descriptor of the caller's for the channel of the tree's prepared host, passed on to every process this one starts; -1 without one.
int prepared_host_channel();
void adopt_prepared_host(int channel);
// Starts the runtime with these arguments and the descriptors at the numbers given; nothing when it must be started the ordinary way.
std::optional<PreparedStart> start_on_prepared_host(const std::vector<std::string> &arguments, const std::vector<std::pair<int, int>> &descriptors);
// Runs the prepared host: does the steps one at a time between requests, and returns in each process forked for a start, with its arguments.
void serve_prepared_starts(int &argc, char **&argv, const std::vector<std::function<void()>> &steps);

}
