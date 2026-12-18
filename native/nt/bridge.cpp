#include "bridge.h"

#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <linux/close_range.h>
#include <optional>
#include <set>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace raven {

namespace {

constexpr const char *manifest_folder = "/usr/share/raven/bridges";

// A file or folder only root changes.
bool root_owned(int descriptor)
{
	struct stat status{};
	return descriptor >= 0 && ::fstat(descriptor, &status) == 0 && status.st_uid == 0 && !(status.st_mode & (S_IWGRP | S_IWOTH));
}

// Opens an absolute path one name at a time from "/", following no link, with `flags` for the last name: every folder below "/" on the
// way and the file itself must be root's alone. -1 otherwise.
int open_trusted(const std::filesystem::path &path, int flags)
{
	if (!path.is_absolute())
		return -1;
	int at = ::open("/", O_PATH | O_DIRECTORY | O_CLOEXEC);
	const auto relative = path.relative_path();
	for (auto part = relative.begin(); part != relative.end() && at >= 0 && (part == relative.begin() || root_owned(at));) {
		const auto name = part->string();
		const bool last = ++part == relative.end();
		const int next = name.empty() || name == "." || name == ".." ? -1 :
			::openat(at, name.c_str(), (last ? flags : O_PATH | O_DIRECTORY) | O_NOFOLLOW | O_CLOEXEC);
		::close(at);
		at = next;
		if (last && root_owned(at))
			return at;
	}
	if (at >= 0)
		::close(at);
	return -1;
}

// The whole of a regular file no larger than `limit`, opened without following a link and without waiting on a FIFO.
std::optional<std::string> read_small(int descriptor, size_t limit)
{
	struct stat status{};
	std::optional<std::string> text;
	if (descriptor >= 0 && ::fstat(descriptor, &status) == 0 && S_ISREG(status.st_mode) && size_t(status.st_size) <= limit) {
		text.emplace(size_t(status.st_size), '\0');
		size_t done = 0;
		for (ssize_t count; done < text->size() && (count = ::read(descriptor, text->data() + done, text->size() - done)) > 0;)
			done += size_t(count);
		text->resize(done);
	}
	if (descriptor >= 0)
		::close(descriptor);
	return text;
}

std::string trimmed(std::string_view text)
{
	const auto first = text.find_first_not_of(" \t\r");
	return first == text.npos ? std::string() : std::string(text.substr(first, text.find_last_not_of(" \t\r") - first + 1));
}

// The helper and the pipe a bridge's manifest names, or why there is none.
struct Manifest {
	std::string helper, pipe, problem;
};

Manifest manifest_of(const std::string &id)
{
	Manifest manifest;
	const auto text = read_small(open_trusted(std::filesystem::path(manifest_folder) / (id + ".conf"), O_RDONLY | O_NONBLOCK), 4096);
	if (!text) {
		manifest.problem = "no manifest that only root writes";
		return manifest;
	}
	std::set<std::string> keys;
	for (size_t at = 0; at < text->size() && manifest.problem.empty();) {
		const auto end = std::min(text->find('\n', at), text->size());
		const auto line = trimmed(std::string_view(*text).substr(at, end - at));
		at = end + 1;
		if (line.empty() || line[0] == '#')
			continue;
		const auto equals = line.find('=');
		const auto key = trimmed(std::string_view(line).substr(0, equals)), value = equals == line.npos ? std::string() : trimmed(line.substr(equals + 1));
		if ((key != "helper" && key != "pipe") || value.empty() || !keys.insert(key).second)
			manifest.problem = "a malformed line: " + line;
		else
			(key == "helper" ? manifest.helper : manifest.pipe) = value;
	}
	if (manifest.pipe.empty())
		manifest.pipe = id;
	if (manifest.problem.empty() && (manifest.helper.empty() || manifest.helper[0] != '/'))
		manifest.problem = "no absolute helper path";
	return manifest;
}

}

bool bridge_token(std::string_view text)
{
	const auto allowed = [](char character, bool first) {
		return (character >= 'a' && character <= 'z') || (character >= '0' && character <= '9') || (!first && (character == '_' || character == '-'));
	};
	if (text.empty() || text.size() > 64)
		return false;
	for (size_t index = 0; index < text.size(); ++index)
		if (!allowed(text[index], index == 0))
			return false;
	return true;
}

BridgePolicy read_bridge_policy(const std::filesystem::path &prefix, bool routed)
{
	// The pipes each declared ID names and the IDs that claim each pipe: a pipe more than one ID claims, an ID that names more than one
	// pipe, and an ID turned off keep their names reserved but get no route, whatever the order of their lines.
	std::map<std::string, std::set<std::string>> pipes_of, claims;
	std::set<std::string> off;
	const auto text = read_small(::open((prefix / "sandbox.conf").c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC), 1 << 20);
	for (size_t at = 0; text && at < text->size();) {
		const auto end = std::min(text->find('\n', at), text->size());
		const std::string_view line = std::string_view(*text).substr(at, end - at);
		at = end + 1;
		const auto space = line.find(' ');
		const auto word = line.substr(0, space);
		if (space == line.npos || (word != "bridge" && word != "bridge-off"))
			continue;
		const auto value = line.substr(space + 1);
		const auto tab = value.find('\t');
		const std::string id(value.substr(0, tab)), pipe(tab == value.npos ? value : value.substr(tab + 1));
		if (!bridge_token(id) || !bridge_token(pipe)) {
			std::fprintf(stderr, "raven: sandbox.conf declares no bridge with \"%.*s\": IDs and pipe names are lowercase letters, digits, _ and -\n",
				int(line.size()), line.data());
			continue;
		}
		pipes_of[id].insert(pipe);
		claims[pipe].insert(id);
		if (word == "bridge-off")
			off.insert(id);
	}
	BridgePolicy policy;
	for (const auto &[pipe, ids] : claims)
		policy.reserved.push_back(pipe);
	if (!routed)
		return policy;
	for (const auto &[id, pipes] : pipes_of) {
		const auto &pipe = *pipes.begin();
		std::string problem = off.count(id) ? "turned off" : pipes.size() > 1 ? "more than one pipe declared" :
			claims[pipe].size() > 1 ? "its pipe declared for another bridge too" : "";
		Manifest manifest;
		if (problem.empty()) {
			manifest = manifest_of(id);
			problem = !manifest.problem.empty() ? manifest.problem : manifest.pipe != pipe ? "its manifest names the pipe " + manifest.pipe : "";
		}
		int helper = -1;
		struct stat status{};
		if (problem.empty() && ((helper = open_trusted(manifest.helper, O_PATH)) < 0 || ::fstat(helper, &status) || !S_ISREG(status.st_mode) ||
				!(status.st_mode & 0111)))
			problem = "no executable helper " + manifest.helper + " that only root writes";
		if (!problem.empty()) {
			if (helper >= 0)
				::close(helper);
			if (problem != "turned off")
				std::fprintf(stderr, "raven: the bridge %s has no route: %s\n", id.c_str(), problem.c_str());
			continue;
		}
		policy.routes[pipe] = {id, manifest.helper, helper};
	}
	return policy;
}

pid_t start_bridge_helper(const BridgePolicy::Route &route, int end, const std::filesystem::path &prefix, const std::string &session)
{
	// The user's session, which a helper reaches its service through, and the launch it serves: nothing else of the runtime's environment.
	std::vector<std::string> variables{"PATH=/usr/bin:/bin", "RAVEN_BRIDGE_FD=3", "RAVEN_BRIDGE_PREFIX=" + prefix.string(), "RAVEN_BRIDGE_SESSION=" + session};
	for (const char *name : {"HOME", "USER", "LOGNAME", "LANG", "XDG_RUNTIME_DIR", "DBUS_SESSION_BUS_ADDRESS"})
		if (const char *value = std::getenv(name))
			variables.push_back(std::string(name) + '=' + value);
	std::vector<char *> environment;
	for (auto &variable : variables)
		environment.push_back(variable.data());
	environment.push_back(nullptr);
	std::string path = route.helper_path;
	char *arguments[] = {path.data(), nullptr};
	const pid_t child = ::fork();
	if (child != 0)
		return child;
	// Only system calls from here on: the broker's memory is a copy.
	sigset_t none;
	sigemptyset(&none);
	::sigprocmask(SIG_SETMASK, &none, nullptr);
	for (int signal = 1; signal < NSIG; ++signal)
		::signal(signal, SIG_DFL);
	// Each descriptor moves above 3 first, so that none is overwritten before it is copied; every other one closes at the exec.
	const int null = ::open("/dev/null", O_RDWR | O_CLOEXEC), quiet = ::fcntl(null, F_DUPFD_CLOEXEC, 10),
		image = ::fcntl(route.helper, F_DUPFD_CLOEXEC, 10), connection = ::fcntl(end, F_DUPFD_CLOEXEC, 10);
	if (quiet < 0 || image < 0 || connection < 0 || ::dup2(quiet, 0) < 0 || ::dup2(quiet, 1) < 0 || ::dup2(connection, 3) < 0 ||
		::syscall(SYS_close_range, 4U, ~0U, CLOSE_RANGE_CLOEXEC) || ::chdir("/"))
		::_exit(127);
	::syscall(SYS_execveat, image, "", arguments, environment.data(), AT_EMPTY_PATH);
	::_exit(127);
}

}
