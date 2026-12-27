#include "sandbox.h"
#include "confine.h"
#include "host_names.h"
#include "registry.h"
#include "text.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstdio>
#include <fcntl.h>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace raven {

namespace {

// The real spelling of a path, links followed as far as the path exists: grants and requests compare in this form, so a link cannot lead
// out of a grant and /home names the same folders as /var/home.
std::filesystem::path real(const std::filesystem::path &host)
{
	// Most requests name what exists, or a new name in a folder that does: the C library follows those links in one walk.
	const auto followed = [](const std::filesystem::path &path) {
		const std::unique_ptr<char, decltype(&std::free)> found(::realpath(path.c_str(), nullptr), &std::free);
		return found ? std::filesystem::path(found.get()) : std::filesystem::path();
	};
	if (auto whole = followed(host); !whole.empty())
		return whole;
	const bool missing = errno == ENOENT;
	if (const auto name = host.filename(); missing && host.has_parent_path() && !name.empty() && name != "." && name != "..")
		if (const auto folder = followed(host.parent_path()); !folder.empty())
			return folder / name;
	std::error_code error;
	auto result = std::filesystem::weakly_canonical(host, error);
	return error ? host.lexically_normal() : result;
}

std::mutex &configuration_lock()
{
	static std::mutex lock;
	return lock;
}

}

bool within(const std::filesystem::path &inner, const std::filesystem::path &outer)
{
	const auto &text = inner.native(), &base = outer.native();
	if (base == "/")
		return true;
	return text.size() >= base.size() && text.compare(0, base.size(), base) == 0 && (text.size() == base.size() || text[base.size()] == '/');
}

Sandbox &sandbox()
{
	static Sandbox instance;
	return instance;
}

void Sandbox::load(const std::filesystem::path &prefix)
{
	directory = prefix;
	configuration_size = -2;
	refresh();
}

void Sandbox::set_program(std::u16string name)
{
	program = std::move(name);
	configuration_size = -2;
	refresh();
}

void Sandbox::add_creator(std::u16string value)
{
	if (std::none_of(creators.begin(), creators.end(), [&](const auto &known) { return equal_fold(known, value); }))
		creators.push_back(std::move(value));
	configuration_size = -2;
}

void Sandbox::refresh() const
{
	if (directory.empty())
		return;
	std::lock_guard guard(configuration_lock());
	const auto file = directory / "sandbox.conf";
	struct stat status{};
	const bool present = ::stat(file.c_str(), &status) == 0;
	// A change is seen by its time and its size: two grants recorded within one tick of the clock still differ in size.
	if (present ? status.st_mtim.tv_sec == configuration_time.tv_sec && status.st_mtim.tv_nsec == configuration_time.tv_nsec &&
			status.st_size == configuration_size : configuration_size == -1)
		return;
	configuration_time = present ? status.st_mtim : timespec{};
	configuration_size = present ? status.st_size : -1;
	configured.clear();
	exposed.clear();
	handlers.clear();
	schemes.clear();
	bridge_names.clear();
	printer_lines.clear();
	serial_lines.clear();
	network_allowed = true;
	std::ifstream input(file);
	for (std::string line; std::getline(input, line);) {
		const auto space = line.find(' ');
		const auto word = line.substr(0, space);
		auto value = space == line.npos ? std::string() : line.substr(space + 1);
		std::u16string owner;
		if (word.starts_with("app-")) {
			const auto tab = value.find('\t');
			owner = from_utf8(value.substr(0, tab));
			value = tab == value.npos ? std::string() : value.substr(tab + 1);
			if (!equal_fold(owner, program) &&
				std::none_of(creators.begin(), creators.end(), [&](const auto &creator) { return equal_fold(owner, creator); }))
				continue;
		}
		if ((word == "read" || word == "write" || word == "app-read" || word == "app-write") && !value.empty() && value.front() == '/')
			configured.push_back({real(value), word.ends_with("write"), owner});
		else if (word == "network")
			network_allowed = value != "off";
		else if (word == "app-network-off")
			network_allowed = false;
		// A scheme names the entry's file and its MIME type: letters, then letters, digits, "+", "-" and ".".
		else if (word == "link" && !value.empty() && std::isalpha(static_cast<unsigned char>(value[0])) &&
			value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+-.") == value.npos) {
			for (auto &character : value)
				character = char(std::tolower(static_cast<unsigned char>(character)));
			schemes.push_back(value);
		}
		// A bridge's name also names its manifest: letters, digits, ".", "_" and "-".
		else if (word == "bridge" && !value.empty() &&
			value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") == value.npos)
			bridge_names.push_back(value);
		else if (word == "serial") {
			const auto tab = value.find('\t');
			if (tab != value.npos && tab && tab + 1 < value.size() && value[tab + 1] == '/')
				serial_lines.emplace_back(value.substr(0, tab), value.substr(tab + 1));
		}
		else if (word == "printer") {
			const auto tab = value.find('\t');
			if (tab != value.npos && tab && tab + 1 < value.size())
				printer_lines.push_back({value.substr(0, tab), value.substr(tab + 1)});
		}
		else if (word == "host-app" || word == "handler") {
			const auto tab = value.find('\t');
			if (tab == value.npos || !tab || tab + 1 == value.size())
				continue;
			if (word == "host-app")
				exposed.push_back({value.substr(0, tab), value.substr(tab + 1)});
			else
				handlers.emplace_back(value.substr(0, tab), value.substr(tab + 1));
		}
	}
}

std::vector<Sandbox::HostApp> Sandbox::host_apps() const
{
	refresh();
	std::lock_guard guard(configuration_lock());
	return exposed;
}

std::string Sandbox::handler(std::string_view kind) const
{
	refresh();
	std::lock_guard guard(configuration_lock());
	for (const auto &[which, choice] : handlers)
		if (equal_fold(from_utf8(which), from_utf8(kind)))
			return choice;
	return {};
}

std::vector<std::string> Sandbox::links() const
{
	refresh();
	std::lock_guard guard(configuration_lock());
	return schemes;
}

std::string Sandbox::bridge(std::u16string_view pipe) const
{
	refresh();
	std::lock_guard guard(configuration_lock());
	for (const auto &name : bridge_names)
		if (equal_fold(from_utf8(name), pipe))
			return name;
	return {};
}

std::string Sandbox::serial_device(std::u16string_view port) const
{
	refresh();
	std::lock_guard guard(configuration_lock());
	for (const auto &[name, device] : serial_lines)
		if (equal_fold(from_utf8(name), port))
			return device;
	return {};
}

std::vector<Sandbox::Printer> Sandbox::printers() const
{
	refresh();
	std::lock_guard guard(configuration_lock());
	return printer_lines;
}

void Sandbox::publish_links() const
{
	if (directory.empty())
		return;
	const char *home = std::getenv("HOME"), *data_home = std::getenv("XDG_DATA_HOME");
	const auto folder = (data_home && *data_home ? std::filesystem::path(data_home) : std::filesystem::path(home ? home : "") / ".local/share") /
		"applications";
	if (!folder.is_absolute())
		return;
	const auto prefix = std::filesystem::absolute(directory).lexically_normal();
	const auto stem = "raven-link-" + hex_text(name_hash(prefix.string())) + "-";
	std::vector<std::string> wanted;
	if (const auto granted = links(); !granted.empty()) {
		NativeRegistry hive(directory / "registry.dat");
		for (const auto &scheme : granted) {
			uint64_t key = 0;
			uint32_t type = 0;
			std::vector<uint8_t> data;
			if (hive.open(0x80000000ULL, from_utf8(scheme), key))
				continue;
			if (!hive.query(key, u"URL Protocol", type, data))
				wanted.push_back(scheme);
			hive.close(key);
		}
	}
	// An argument of Exec, quoted as the desktop entry specification asks, then escaped again as a string of the file.
	const auto quoted = [](const std::string &text) {
		std::string result = "\"";
		for (const char character : text)
			result += character == '"' || character == '`' || character == '$' ? std::string("\\\\") + character :
				character == '\\' ? std::string("\\\\\\\\") : character == '%' ? std::string("%%") : std::string(1, character);
		return result + '"';
	};
	std::error_code error;
	const auto runtime = std::filesystem::read_symlink("/proc/self/exe", error).parent_path();
	// The window system this runtime was given, or Wayland when there is a session for it, as a restarted program gets.
	const char *options = std::getenv("RAVEN_CHILD_OPTIONS");
	const std::string desktop = options && std::string_view(options).find("--desktop=x11") != std::string_view::npos ? " --desktop=x11" :
		std::getenv("WAYLAND_DISPLAY") ? " --desktop=wayland" : "";
	// A path with a line break or another control character would add lines of its own to the entry: such a prefix gets none.
	const auto plain = [](const std::string &text) {
		return std::none_of(text.begin(), text.end(), [](unsigned char character) { return character < ' ' || character == 0x7f; });
	};
	if (!plain(prefix.string()) || !plain(runtime.string()))
		wanted.clear();
	std::string name;
	for (const char character : prefix.filename().string())
		name += static_cast<unsigned char>(character) < ' ' ? ' ' : character;
	for (const auto &scheme : wanted) {
		const auto text = "[Desktop Entry]\nType=Application\nName=" + name + " (Raven)\nExec=env " + quoted("RAVEN_PREFIX=" + prefix.string()) + ' ' +
			quoted((runtime / "raven").string()) + " --run-process --execution=native --timeout-ms=86400000" + desktop + ' ' +
			quoted((prefix / "drive_c/windows/system32/rundll32.exe").string()) + " -- shell32.dll,ShellExec_RunDLL %u\nMimeType=x-scheme-handler/" +
			scheme + ";\nNoDisplay=true\n";
		const auto entry = folder / (stem + scheme + ".desktop");
		std::ifstream existing(entry);
		const std::string before((std::istreambuf_iterator<char>(existing)), {});
		if (before == text)
			continue;
		std::filesystem::create_directories(folder, error);
		const auto partial = folder / (stem + scheme + ".desktop.partial");
		std::ofstream(partial, std::ios::trunc) << text;
		std::filesystem::rename(partial, entry, error);
	}
	for (const auto &file : std::filesystem::directory_iterator(folder, error)) {
		const auto filename = file.path().filename().string();
		if (filename.starts_with(stem) && filename.ends_with(".desktop") &&
			std::find(wanted.begin(), wanted.end(), filename.substr(stem.size(), filename.size() - stem.size() - 8)) == wanted.end())
			std::filesystem::remove(file.path(), error);
	}
}

Sandbox::Access Sandbox::access_as(const std::filesystem::path &host, std::u16string_view other, bool descendant) const
{
	Sandbox as;
	as.session = session;
	as.system = system;
	as.creators = creators;
	if (descendant)
		as.creators.push_back(program);
	as.set_program(std::u16string(other));
	as.load(directory);
	return as.access(host);
}

bool Sandbox::open_on_host(std::string_view name, const std::vector<std::string> &targets) const
{
	// A runtime started inside a confinement, and the broker it starts, are inside it too: the broker outside every confinement starts
	// the Linux program.
	if (host_brokered())
		return forwarded_host(name, targets, to_utf8(parent_program));
	// A confined runtime would confine the Linux program too: the broker starts it, after the same checks.
	if (confined())
		return brokered_host(name, targets);
	return launch_on_host(name, targets, parent_program, false);
}

bool Sandbox::launch_on_host(std::string_view name, const std::vector<std::string> &targets, std::u16string_view caller, bool own) const
{
	std::string desktop;
	for (const auto &app : host_apps())
		if (equal_fold(from_utf8(app.name), from_utf8(name)))
			desktop = app.desktop;
	// The desktop entry is found where the desktop finds it; its name is a plain file name.
	if (desktop.empty() || desktop.find('/') != desktop.npos)
		return false;
	if (!desktop.ends_with(".desktop"))
		desktop += ".desktop";
	std::vector<std::string> folders;
	const char *home = std::getenv("HOME"), *data_home = std::getenv("XDG_DATA_HOME"), *data = std::getenv("XDG_DATA_DIRS");
	folders.push_back(data_home && *data_home ? std::string(data_home) : std::string(home ? home : "") + "/.local/share");
	for (std::string_view rest = data && *data ? data : "/usr/local/share:/usr/share"; !rest.empty();) {
		const auto colon = rest.find(':');
		folders.emplace_back(rest.substr(0, colon));
		rest = colon == rest.npos ? std::string_view() : rest.substr(colon + 1);
	}
	std::filesystem::path entry;
	std::error_code error;
	for (const auto &folder : folders)
		if (std::filesystem::is_regular_file(std::filesystem::path(folder) / "applications" / desktop, error)) {
			entry = std::filesystem::path(folder) / "applications" / desktop;
			break;
		}
	if (entry.empty())
		return false;
	// Every path must be one the program that asked reaches; an address must be a web or mail one.
	std::vector<std::string> arguments{"gio", "launch", entry.string()};
	for (const auto &target : targets) {
		const auto colon = target.find(':');
		if (colon != target.npos && colon > 1 && target.front() != '/') {
			const auto scheme = target.substr(0, colon);
			if (scheme != "http" && scheme != "https" && scheme != "mailto" && scheme != "ftp")
				return false;
		} else {
			const auto reaches = [](Access reach) { return reach == Access::read || reach == Access::write; };
			const bool absolute = !target.empty() && target.front() == '/';
			const bool in_prefix = !target.empty() && std::string_view(target).starts_with(directory.string() + "/");
			if (!in_prefix && (!absolute || !reaches(access_as(target, caller, own)) || (own && !reaches(access(target))))) {
				refuse(target, "open-on-host");
				return false;
			}
		}
		arguments.push_back(target);
	}
	// gio starts the program apart from the runtime, as the desktop would.
	const pid_t child = ::fork();
	if (child == 0) {
		if (::fork() == 0) {
			::setsid();
			std::vector<char *> argv;
			for (auto &argument : arguments)
				argv.push_back(argument.data());
			argv.push_back(nullptr);
			::execvp("gio", argv.data());
			::_exit(127);
		}
		::_exit(0);
	}
	if (child < 0)
		return false;
	int status = 0;
	while (::waitpid(child, &status, 0) < 0 && errno == EINTR) {}
	return true;
}

void Sandbox::grant(const std::filesystem::path &host, bool write)
{
	const auto path = real(host);
	for (auto &existing : session)
		if (existing.host == path) {
			existing.write = existing.write || write;
			return;
		}
	session.push_back({path, write, {}});
}

void Sandbox::allow_reading(const std::filesystem::path &host)
{
	std::error_code error;
	if (std::filesystem::exists(host, error))
		system.push_back({real(host), false, {}});
}

void Sandbox::allow_system_reading()
{
	std::error_code error;
	allow_reading(std::filesystem::read_symlink("/proc/self/exe", error).parent_path());
	for (const char *fonts : {"/usr/share/fonts", "/usr/local/share/fonts"})
		allow_reading(fonts);
#ifdef RAVEN_FONT_DIRECTORY
	allow_reading(RAVEN_FONT_DIRECTORY);
#endif
}

bool Sandbox::record(const std::filesystem::path &host, bool write, std::u16string_view owner)
{
	return trusted_program && append(host, write, owner);
}

void Sandbox::hand_over(const std::filesystem::path &file)
{
	std::error_code error;
	if (!program.empty() && std::filesystem::is_regular_file(file, error) && !within(real(file), real(directory)) && access(file) != Access::write)
		append(file, true, program);
	grant(file, true);
}

bool Sandbox::append(const std::filesystem::path &host, bool write, std::u16string_view owner)
{
	// Each grant is a line, with a tab after the program: a name that holds either would write lines of its own.
	if (directory.empty() || !host.is_absolute() || real(host).string().find_first_of("\r\n") != std::string::npos ||
		owner.find_first_of(u"\t\r\n") != owner.npos)
		return false;
	{
		std::lock_guard guard(configuration_lock());
		std::ofstream output(directory / "sandbox.conf", std::ios::app);
		if (owner.empty())
			output << (write ? "write " : "read ") << real(host).string() << '\n';
		else
			output << (write ? "app-write " : "app-read ") << to_utf8(owner) << '\t' << real(host).string() << '\n';
		if (!output)
			return false;
	}
	refresh();
	return true;
}

std::vector<Sandbox::Grant> Sandbox::grants() const
{
	refresh();
	std::lock_guard guard(configuration_lock());
	auto all = session;
	all.insert(all.end(), configured.begin(), configured.end());
	all.insert(all.end(), system.begin(), system.end());
	return all;
}

bool Sandbox::network() const
{
	refresh();
	return network_allowed;
}

bool Sandbox::reaches(const sockaddr *address, socklen_t length) const
{
	if (!address || length < socklen_t(sizeof(sa_family_t)) || network())
		return true;
	char text[INET6_ADDRSTRLEN] = {};
	if (address->sa_family == AF_INET && length >= socklen_t(sizeof(sockaddr_in))) {
		const auto *ip = reinterpret_cast<const sockaddr_in *>(address);
		if ((ntohl(ip->sin_addr.s_addr) >> 24) == 127)
			return true;
		::inet_ntop(AF_INET, &ip->sin_addr, text, sizeof(text));
	} else if (address->sa_family == AF_INET6 && length >= socklen_t(sizeof(sockaddr_in6))) {
		const auto *ip = reinterpret_cast<const sockaddr_in6 *>(address);
		if (IN6_IS_ADDR_LOOPBACK(&ip->sin6_addr) || (IN6_IS_ADDR_V4MAPPED(&ip->sin6_addr) && ip->sin6_addr.s6_addr[12] == 127))
			return true;
		::inet_ntop(AF_INET6, &ip->sin6_addr, text, sizeof(text));
	} else {
		// A local socket stays on the computer; any other family is a network.
		if (address->sa_family == AF_UNIX)
			return true;
		std::snprintf(text, sizeof(text), "family %d", int(address->sa_family));
	}
	refuse(text, "network");
	return false;
}

Sandbox::Access Sandbox::access(const std::filesystem::path &host) const
{
	if (trusted_program)
		return Access::write;
	const auto path = real(host);
	refresh();
	std::lock_guard guard(configuration_lock());
	Access result = Access::none;
	for (const std::vector<Grant> *kind : std::initializer_list<const std::vector<Grant> *>{&session, &configured, &system})
		for (const auto &grant : *kind) {
			if (within(path, grant.host)) {
				if (grant.write)
					return Access::write;
				result = Access::read;
			} else if (result == Access::none && within(grant.host, path)) {
				result = Access::traverse;
			}
		}
	return result;
}

bool Sandbox::shared(const std::filesystem::path &host) const
{
	refresh();
	const auto path = real(host);
	std::lock_guard guard(configuration_lock());
	return std::any_of(configured.begin(), configured.end(),
		[&](const Grant &grant) { return grant.write && grant.program.empty() && within(path, grant.host); });
}

void Sandbox::refuse(const std::filesystem::path &host, std::string_view operation) const
{
	if (directory.empty())
		return;
	static std::mutex lock;
	std::lock_guard guard(lock);
	const auto log_file = directory / "sandbox.log";
	std::error_code error;
	// The log keeps the latest refusals: past a megabyte it starts again.
	if (std::filesystem::file_size(log_file, error) > (1u << 20) && !error)
		std::filesystem::remove(log_file, error);
	// The broker writes here from outside the confinement, and the program can write the prefix: a link it put at this name must not lead
	// the line to another file.
	const int descriptor = ::open(log_file.c_str(), O_WRONLY | O_APPEND | O_CREAT | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0666);
	if (descriptor < 0)
		return;
	struct stat status{};
	if (::fstat(descriptor, &status) || !S_ISREG(status.st_mode) || status.st_nlink != 1) {
		::close(descriptor);
		return;
	}
	char stamp[32];
	const auto now = std::time(nullptr);
	std::tm parts{};
	::localtime_r(&now, &parts);
	std::strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M:%S", &parts);
	std::string line = std::string(stamp) + '\t' + (program.empty() ? "-" : to_utf8(program)) + '\t' + std::string(operation) + '\t' + host.string();
	std::replace_if(line.begin(), line.end(), [](unsigned char letter) { return letter == '\n' || letter == '\r'; }, '?');
	line += '\n';
	[[maybe_unused]] const auto written = ::write(descriptor, line.data(), line.size());
	::close(descriptor);
}

bool Sandbox::compose_mail(std::string_view address, const std::vector<std::string> &files) const
{
	if (host_brokered())
		return forwarded_mail(address, files, to_utf8(program));
	if (confined())
		return brokered_mail(address, files);
	return compose_on_host(address, files, program, false);
}

bool Sandbox::compose_on_host(std::string_view address, const std::vector<std::string> &files, std::u16string_view caller, bool own) const
{
	if (!address.starts_with("mailto:") || std::any_of(address.begin(), address.end(), [](unsigned char letter) { return letter <= ' ' || letter == 0x7f; }))
		return false;
	if (files.empty())
		return open_address(address);
	const auto reaches = [](Access reach) { return reach == Access::read || reach == Access::write; };
	std::vector<std::string> arguments{"xdg-email", "--utf8"};
	for (const auto &file : files) {
		if (!file.starts_with('/') || !reaches(access(file)) || (own && !reaches(access_as(file, caller, true)))) {
			refuse(file, "compose-mail");
			return false;
		}
		arguments.push_back("--attach");
		arguments.push_back(file);
	}
	arguments.emplace_back(address);
	// The portal takes attachments as descriptors, which only this tool of the desktop passes on; what it exits with tells whether a mail
	// program took the message.
	const pid_t child = ::fork();
	if (child == 0) {
		::setsid();
		std::vector<char *> argv;
		for (auto &argument : arguments)
			argv.push_back(argument.data());
		argv.push_back(nullptr);
		::execvp("xdg-email", argv.data());
		::_exit(127);
	}
	int status = 0;
	while (child > 0 && ::waitpid(child, &status, 0) < 0 && errno == EINTR) {}
	return child > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

// Text as a GVariant string for gdbus: quoted, its quotes and backslashes escaped, and control characters written as \u escapes.
static std::string gvariant_string(std::string_view text)
{
	std::string quoted = "'";
	for (const char character : text) {
		if (character == '\\' || character == '\'')
			quoted += '\\';
		if (static_cast<unsigned char>(character) < 0x20 || character == 0x7f) {
			char escape[8];
			std::snprintf(escape, sizeof escape, "\\u%04x", unsigned(static_cast<unsigned char>(character)));
			quoted += escape;
		} else {
			quoted += character;
		}
	}
	return quoted + '\'';
}

bool Sandbox::open_address(std::string_view address) const
{
	// A confined runtime cannot reach the desktop's handlers: the broker opens the address, after the same checks; the one outside
	// every confinement for a runtime started inside one.
	if (host_brokered())
		return forwarded_address(address);
	if (confined())
		return brokered_address(address);
	const auto scheme = address.substr(0, address.find(':'));
	std::string lower(scheme);
	for (auto &character : lower)
		character = char(std::tolower(static_cast<unsigned char>(character)));
	bool whole = scheme.size() < address.size();
	for (const char character : address)
		whole = whole && static_cast<unsigned char>(character) > ' ' && character != 0x7f;
	if (!whole || (lower != "http" && lower != "https" && lower != "ftp" && lower != "mailto" && lower != "tel")) {
		refuse(std::string(address), "open-address");
		return false;
	}
	const auto quoted = gvariant_string(address);
	const std::string text(address);
	const pid_t child = ::fork();
	if (child == 0) {
		::setsid();
		if (::fork() == 0) {
			::execlp("gdbus", "gdbus", "call", "--session", "--dest", "org.freedesktop.portal.Desktop", "--object-path",
				"/org/freedesktop/portal/desktop", "--method", "org.freedesktop.portal.OpenURI.OpenURI", "", quoted.c_str(), "{}",
				static_cast<char *>(nullptr));
			::_exit(127);
		}
		int status = 0;
		::wait(&status);
		if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
			::_exit(0);
		::execlp("xdg-open", "xdg-open", text.c_str(), static_cast<char *>(nullptr));
		::_exit(127);
	}
	return child > 0;
}

bool Sandbox::notify(std::string_view application, std::string_view title, std::string_view text) const
{
	if (host_brokered())
		return forwarded_notice(application, title, text);
	if (confined())
		return brokered_notice(application, title, text);
	const auto name = gvariant_string(application), summary = gvariant_string(title), body = gvariant_string(text);
	const std::string plain_name(application), plain_title(title), plain_text(text);
	const pid_t child = ::fork();
	if (child == 0) {
		::setsid();
		if (::fork() == 0) {
			// Notify(app_name, replaces_id, app_icon, summary, body, actions, hints, expire_timeout): a new notification, no actions,
			// the server's own timeout.
			::execlp("gdbus", "gdbus", "call", "--session", "--dest", "org.freedesktop.Notifications", "--object-path",
				"/org/freedesktop/Notifications", "--method", "org.freedesktop.Notifications.Notify", name.c_str(), "0", "''",
				summary.c_str(), body.c_str(), "@as []", "@a{sv} {}", "-1", static_cast<char *>(nullptr));
			::_exit(127);
		}
		int status = 0;
		::wait(&status);
		if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
			::_exit(0);
		::execlp("notify-send", "notify-send", "--app-name", plain_name.c_str(), "--", plain_title.c_str(), plain_text.c_str(),
			static_cast<char *>(nullptr));
		::_exit(127);
	}
	return child > 0;
}

std::vector<std::string> Sandbox::child_options(bool trusted_child) const
{
	// The grants of this run become the child's. The child reads the sandbox.conf lines of this program and its creators itself, so a line
	// taken back also leaves the child. A trusted program sees every host file without a grant: none goes to or from one, which also keeps
	// a trusted child's launch within one message to the broker.
	// shortcut: a child runs in the confinement its creator made at its start, so a grant the file dialog records after that reaches
	// the child's checks but not its confinement until the creator starts again; upgrade by sending such opens to the outer broker.
	std::vector<std::string> options;
	if (!trusted_program && !trusted_child) {
		for (const auto &grant : session)
			options.push_back(std::string(grant.write ? "--grant-write=" : "--grant-read=") + grant.host.string());
		for (const auto &creator : creators)
			options.push_back("--grant-program=" + to_utf8(creator));
		if (!program.empty())
			options.push_back("--grant-program=" + to_utf8(program));
	}
	if (!program.empty())
		options.push_back("--parent-program=" + to_utf8(program));
	return options;
}

}
