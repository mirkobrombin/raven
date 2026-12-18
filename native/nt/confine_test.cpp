#include "child_process.h"
#include "confine.h"
#include "handle_channel.h"
#include "sandbox.h"

#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <linux/landlock.h>
#include <poll.h>
#include <cstddef>
#include <cstring>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

static void check(bool condition, const char *message)
{
	if (!condition) {
		std::cerr << message << '\n';
		std::exit(1);
	}
}

static bool opens(const std::filesystem::path &file, int flags = O_RDONLY)
{
	const int descriptor = ::open(file.c_str(), flags | O_CLOEXEC, 0644);
	if (descriptor >= 0)
		::close(descriptor);
	return descriptor >= 0;
}

// A socket listening outside the confinement, by an abstract name or by a socket file.
static int listening(const std::string &name, bool abstract, sockaddr_un &address, socklen_t &length)
{
	std::memset(&address, 0, sizeof(address));
	address.sun_family = AF_UNIX;
	std::memcpy(address.sun_path + (abstract ? 1 : 0), name.data(), name.size());
	length = socklen_t(offsetof(sockaddr_un, sun_path) + name.size() + (abstract ? 1 : 0));
	const int descriptor = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (descriptor < 0 || ::bind(descriptor, reinterpret_cast<sockaddr *>(&address), length) || ::listen(descriptor, 4))
		return -1;
	return descriptor;
}

static bool reaches(const sockaddr_un &address, socklen_t length)
{
	const int descriptor = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	const bool done = descriptor >= 0 && !::connect(descriptor, reinterpret_cast<const sockaddr *>(&address), length);
	if (descriptor >= 0)
		::close(descriptor);
	return done;
}

// One request on a broker channel, framed as the runtime frames it, with `descriptor` attached when there is one: the answer's value and
// errno, and in `rest` what follows them.
static std::pair<int64_t, int> ask_broker(int channel, const std::string &request, int descriptor = -1, std::string *rest = nullptr)
{
	iovec data{const_cast<char *>(request.data()), request.size()};
	alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))]{};
	msghdr message{};
	message.msg_iov = &data;
	message.msg_iovlen = 1;
	if (descriptor >= 0) {
		message.msg_control = control;
		message.msg_controllen = sizeof(control);
		auto *header = CMSG_FIRSTHDR(&message);
		header->cmsg_level = SOL_SOCKET;
		header->cmsg_type = SCM_RIGHTS;
		header->cmsg_len = CMSG_LEN(sizeof(int));
		std::memcpy(CMSG_DATA(header), &descriptor, sizeof(int));
	}
	char reply[4096];
	if (::sendmsg(channel, &message, MSG_NOSIGNAL) != ssize_t(request.size()))
		return {-2, 0};
	const auto got = ::recv(channel, reply, sizeof(reply), 0);
	if (got < 12)
		return {-2, 0};
	int64_t value;
	int error;
	std::memcpy(&value, reply, 8);
	std::memcpy(&error, reply + 8, 4);
	if (rest)
		rest->assign(reply + 12, size_t(got - 12));
	return {value, error};
}

// A runtime the confined one starts, as a program of its own: it confines itself in turn and opens a document with a Linux program of
// the prefix. It holds nothing of the runtime that started it but the channel it was handed, as a runtime started by exec does.
static int inner_runtime(const std::filesystem::path &root, const char *channel)
{
	if (channel)
		raven::adopt_host_broker(std::atoi(channel));
	raven::sandbox().set_program(u"C:\\Program Files\\Raven\\Host\\Viewer.exe");
	raven::sandbox().set_parent(u"C:\\Tools\\Editor.exe");
	raven::sandbox().load(root / "prefix");
	check(raven::confine(root / "prefix"), "the inner runtime is not confined");
	// The runtime that started this one is confined apart from it, so its executable cannot be read; the request socket it keeps names
	// it as a runtime of the prefix, and the test's first process, which keeps none, is not taken for one.
	char executable[64];
	check(::readlink(("/proc/" + std::to_string(::getppid()) + "/exe").c_str(), executable, sizeof(executable)) < 0 && errno == EACCES,
		"the inner runtime reads the executable of the runtime that started it");
	check(raven::runtime_process_alive(::getppid()), "the inner runtime does not see the runtime that started it");
	check(raven::process_request_channel(::getppid()) != nullptr, "the inner runtime cannot reach the runtime that started it");
	if (const char *first = std::getenv("RAVEN_CONFINE_TEST_FIRST"))
		check(!raven::runtime_process_alive(std::atoi(first)), "the inner runtime takes a process without a request socket for a runtime");
	check(raven::sandbox().open_on_host("Viewer", {}), "the inner runtime cannot open with a Linux program of the prefix");
	check(!raven::sandbox().open_on_host("Viewer", {(root / "home/.ssh/id").string()}),
		"the inner runtime hands a Linux program a file neither program reaches");
	return 0;
}

// A child runtime that outlives the confined launcher that started it: waits until the launcher has exited, then still uses its
// linked broker for host requests and nested links.
static int surviving_inner(const std::filesystem::path &root, int channel, int sync_read, int result_write)
{
	char go = 0;
	check(::read(sync_read, &go, 1) == 1 && go == 'g', "the surviving child did not receive the start signal");
	::close(sync_read);
	raven::adopt_host_broker(channel);
	raven::sandbox().set_program(u"C:\\Program Files\\Raven\\Host\\Viewer.exe");
	raven::sandbox().set_parent(u"C:\\Tools\\Editor.exe");
	raven::sandbox().load(root / "prefix");
	check(raven::confine(root / "prefix"), "the surviving child is not confined");
	check(raven::sandbox().open_on_host("Viewer", {}), "the surviving child cannot open with a Linux program after launcher exit");
	check(!raven::sandbox().open_on_host("Viewer", {(root / "home/.ssh/id").string()}),
		"the surviving child hands a Linux program a file neither program reaches");
	const int nested = raven::host_broker_channel();
	check(nested >= 0, "the surviving child cannot obtain a nested broker channel");
	::close(nested);
	const char ok = '0';
	check(::write(result_write, &ok, 1) == 1, "the surviving child could not report its result");
	::close(result_write);
	return 0;
}

static int surviving_launcher(const std::filesystem::path &root, int sync_read, int result_write)
{
	raven::sandbox().set_program(u"C:\\Tools\\Editor.exe");
	raven::sandbox().load(root / "prefix");
	check(raven::confine(root / "prefix"), "the launcher is not confined");
	const int channel = raven::host_broker_channel();
	check(channel >= 0, "the launcher could not obtain a linked broker channel");
	char self[4096];
	const auto length = ::readlink("/proc/self/exe", self, sizeof(self) - 1);
	check(length > 0, "the launcher cannot name itself");
	self[length] = '\0';
	const pid_t child = ::fork();
	if (child == 0) {
		::fcntl(channel, F_SETFD, 0);
		::fcntl(sync_read, F_SETFD, 0);
		::fcntl(result_write, F_SETFD, 0);
		const std::string tree = root.string(), handed = std::to_string(channel),
			sync = std::to_string(sync_read), result = std::to_string(result_write);
		::execl(self, self, "--surviving-inner", tree.c_str(), handed.c_str(), sync.c_str(), result.c_str(), nullptr);
		std::_Exit(127);
	}
	::close(channel);
	::close(sync_read);
	::close(result_write);
	return child > 0 ? 0 : 1;
}

int main(int count, char **arguments)
{
	if (count >= 6 && std::string_view(arguments[1]) == "--surviving-inner")
		return surviving_inner(arguments[2], std::atoi(arguments[3]), std::atoi(arguments[4]), std::atoi(arguments[5]));
	if (count >= 5 && std::string_view(arguments[1]) == "--launcher")
		return surviving_launcher(arguments[2], std::atoi(arguments[3]), std::atoi(arguments[4]));
	if (count >= 3 && std::string_view(arguments[1]) == "--inner")
		return inner_runtime(arguments[2], count >= 4 ? arguments[3] : nullptr);
	if (::syscall(SYS_landlock_create_ruleset, nullptr, 0, LANDLOCK_CREATE_RULESET_VERSION) < 1) {
		std::cout << "the kernel has no Landlock\n";
		return 0;
	}
	// Beside the runtime's folder, which the confinement leaves readable, not inside it; and in the home when the build itself is under a
	// system folder the confinement leaves readable too.
	auto root = std::filesystem::absolute("..").lexically_normal() / "confine-test-tree";
	for (const char *system : {"/usr/", "/opt/", "/etc/", "/run/", "/tmp/", "/var/cache/"})
		if (root.string().starts_with(system) && std::getenv("HOME"))
			root = std::filesystem::path(std::getenv("HOME")) / ".raven-confine-test";
	std::filesystem::remove_all(root);
	for (const auto *folder : {"prefix", "granted", "later", "drafts", "home/.ssh", "home/.gnupg", "dxvk", "vkd3d"})
		std::filesystem::create_directories(root / folder);
	std::ofstream(root / "dxvk/dxgi.dll") << "MZ";
	std::ofstream(root / "vkd3d/d3d12.dll") << "MZ";
	std::ofstream(root / "home/.ssh/id") << "key";
	std::ofstream(root / "granted/letter.txt") << "letter";
	std::ofstream(root / "later/picture.png") << "picture";
	// A Linux program the desktop lists, outside every folder the confinement leaves open, and a gio that notes the entry it launches.
	std::filesystem::create_directories(root / "host/applications");
	std::filesystem::create_directories(root / "host/bin");
	std::ofstream(root / "host/applications/viewer.desktop") << "[Desktop Entry]\nName=Viewer\n";
	std::ofstream(root / "host/bin/gio") << "#!/bin/sh\ncat \"$2\" > '" << (root / "launched").string() << "'\n";
	std::filesystem::permissions(root / "host/bin/gio", std::filesystem::perms::owner_all);
	::setenv("XDG_DATA_HOME", (root / "host").c_str(), 1);
	::setenv("PATH", ((root / "host/bin").string() + ":" + (std::getenv("PATH") ? std::getenv("PATH") : "/usr/bin:/bin")).c_str(), 1);

	char self[4096];
	const auto length = ::readlink("/proc/self/exe", self, sizeof(self) - 1);
	check(length > 0, "the test cannot name itself");
	self[length] = '\0';

	// A child runtime started inside confinement must keep its linked broker after the parent launcher exits.
	{
		std::ofstream(root / "prefix/sandbox.conf") << "host-app Viewer\tviewer\n";
		std::filesystem::remove(root / "launched");
		int sync_pipe[2], result_pipe[2];
		check(::pipe2(sync_pipe, O_CLOEXEC) == 0 && ::pipe2(result_pipe, O_CLOEXEC) == 0, "cannot create surviving-child test pipes");
		const pid_t launcher = ::fork();
		if (launcher == 0) {
			::close(sync_pipe[1]);
			::close(result_pipe[0]);
			::fcntl(sync_pipe[0], F_SETFD, 0);
			::fcntl(result_pipe[1], F_SETFD, 0);
			::setenv("XDG_CACHE_HOME", (root / "launcher-cache").c_str(), 1);
			const std::string tree = root.string(), sync = std::to_string(sync_pipe[0]), result = std::to_string(result_pipe[1]);
			::execl(self, self, "--launcher", tree.c_str(), sync.c_str(), result.c_str(), nullptr);
			std::_Exit(127);
		}
		::close(sync_pipe[0]);
		::close(result_pipe[1]);
		int launcher_status = 0;
		::waitpid(launcher, &launcher_status, 0);
		check(WIFEXITED(launcher_status) && !WEXITSTATUS(launcher_status), "the surviving-child launcher failed");
		// Give the kernel a moment to deliver PDEATHSIG if the linked broker still dies with the launcher.
		::usleep(50000);
		const char go = 'g';
		check(::write(sync_pipe[1], &go, 1) == 1, "cannot signal surviving child");
		::close(sync_pipe[1]);
		char result = 0;
		const auto got = ::read(result_pipe[0], &result, 1);
		check(got == 1 && result == '0', "the surviving child lost its linked broker after launcher exit");
		// Every broker in the chain inherited result_write by fork, so EOF proves the child and its linked broker both exited.
		pollfd closed{result_pipe[0], POLLIN, 0};
		char eof = 0;
		check(::poll(&closed, 1, 2000) == 1 && ::read(result_pipe[0], &eof, 1) == 0,
			"the linked broker did not exit after its surviving child exited");
		::close(result_pipe[0]);
		for (int waited = 0; waited < 100 && !std::filesystem::exists(root / "launched"); ++waited)
			::usleep(10000);
		check(std::filesystem::exists(root / "launched"), "the surviving child's host launch left no output");
		std::filesystem::remove(root / "prefix/sandbox.conf");
		std::filesystem::remove(root / "launched");
	}

	// A host service on an abstract name, and one on a socket file in a folder the confinement leaves open.
	sockaddr_un abstract_address{}, file_address{};
	socklen_t abstract_length = 0, file_length = 0;
	const int abstract_service = listening("raven-confine-test-" + std::to_string(::getpid()), true, abstract_address, abstract_length);
	const int file_service = listening((root / "prefix/service").string(), false, file_address, file_length);
	check(abstract_service >= 0 && file_service >= 0, "the test cannot listen");

	// A cache folder under a folder the program writes, here the prefix, can be a link that an earlier run planted, and so can a link
	// there that the cache folder leads through: the cache folders then get no rules, and none is made where the link points.
	std::filesystem::create_directories(root / "home/.config/fontconfig");
	std::filesystem::create_directory_symlink(root / "home/.config", root / "prefix/cache");
	std::filesystem::create_directory_symlink(root / "prefix/cache", root / "home/cache");
	for (const char *planted_cache : {"prefix/cache", "home/cache"})
		if (const pid_t planted = ::fork(); planted == 0) {
			::setenv("XDG_CACHE_HOME", (root / planted_cache).c_str(), 1);
			std::_Exit(raven::confine(root / "prefix") && !opens(root / "home/.config/fontconfig/fonts.conf", O_WRONLY | O_CREAT) &&
				!std::filesystem::exists(root / "home/.config/raven-roots") ? 0 : 1);
		} else {
			int planted_status = 0;
			::waitpid(planted, &planted_status, 0);
			check(WIFEXITED(planted_status) && !WEXITSTATUS(planted_status), "the confined runtime writes where a link on the way to its cache folder points");
		}

	::setenv("RAVEN_PREFIX", (root / "prefix").c_str(), 1);
	::setenv("RAVEN_CONFINE_TEST_FIRST", std::to_string(::getpid()).c_str(), 1);
	// The confined checks run in a child, so that this process can remove the tree afterwards.
	const pid_t child = ::fork();
	if (child > 0) {
		int status = 0;
		::waitpid(child, &status, 0);
		// The Linux program the inner runtime opened was started outside the confinement, where it reads its desktop entry.
		bool launched = false;
		for (int waited = 0; waited < 100 && !launched; ++waited) {
			std::ifstream note(root / "launched");
			std::string line;
			launched = std::getline(note, line) && line == "[Desktop Entry]";
			if (!launched)
				::usleep(50000);
		}
		std::filesystem::remove_all(root);
		if (WIFEXITED(status) && !WEXITSTATUS(status) && !launched) {
			std::cerr << "the Linux program a runtime started inside the confinement opens is not started outside it\n";
			return 1;
		}
		return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
	}
	raven::sandbox().set_program(u"C:\\Tools\\Editor.exe");
	raven::sandbox().load(root / "prefix");
	raven::sandbox().grant(root / "granted", false);
	raven::enable_process_requests();
	// The Direct3D libraries come from the folders RAVEN_D3D_DIRECTORY lists, each of which the confined runtime still reads.
	::setenv("RAVEN_D3D_DIRECTORY", ((root / "dxvk").string() + ":" + (root / "vkd3d").string()).c_str(), 1);
	// The person's cache folder, where the graphics drivers keep their shader caches; nvidia is the one the host's programs share.
	::setenv("XDG_CACHE_HOME", (root / "cache").c_str(), 1);
	std::filesystem::create_directories(root / "cache/nvidia");
	// A link someone planted at a cache leaf, to a folder the confinement keeps closed.
	std::filesystem::create_directory_symlink(root / "home/.gnupg", root / "cache/fontconfig");
	// XDG_CACHE_HOME holds the caches without HOME too.
	const std::string home = std::getenv("HOME") ? std::getenv("HOME") : "";
	::unsetenv("HOME");
	check(raven::confine(root / "prefix"), "the runtime is not confined");
	if (!home.empty())
		::setenv("HOME", home.c_str(), 1);
	check(raven::confined(), "the runtime does not know it is confined");

	check(!opens(root / "home/.ssh/id") && errno == EACCES, "the confined runtime reads a host file it was not granted");
	check(opens(root / "granted/letter.txt"), "the confined runtime cannot read its grant");
	check(!opens(root / "granted/new.txt", O_WRONLY | O_CREAT), "the confined runtime writes into a folder granted for reading");
	check(opens(root / "prefix/settings.ini", O_WRONLY | O_CREAT), "the confined runtime cannot write into its prefix");
	check(opens("/usr"), "the confined runtime cannot read the system");
	check(opens(root / "dxvk/dxgi.dll") && opens(root / "vkd3d/d3d12.dll"), "the confined runtime cannot read the Direct3D libraries");
#ifdef RAVEN_FONT_DIRECTORY
	check(opens(std::filesystem::path(RAVEN_FONT_DIRECTORY) / "LiberationSans-Regular.ttf"), "the confined runtime cannot read its fonts");
#endif
	const char *nvidia_cache = std::getenv("__GL_SHADER_DISK_CACHE_PATH");
	check(nvidia_cache && nvidia_cache == (root / "cache/raven-nvidia").string() && opens(root / "cache/raven-nvidia/index", O_WRONLY | O_CREAT),
		"the confined runtime cannot write NVIDIA's shader cache");
	check(opens(root / "cache/mesa_shader_cache_sf/index", O_WRONLY | O_CREAT),
		"the confined runtime cannot write Mesa's single-file shader cache");
	check(!opens(root / "cache/nvidia/index", O_WRONLY | O_CREAT) && errno == EACCES, "the confined runtime writes the shader cache the host's programs share");
	check(!opens(root / "cache/fontconfig/key", O_WRONLY | O_CREAT) && errno == EACCES, "the confined runtime writes through a link at a cache leaf");

	// A grant recorded while the program runs reaches it through the broker, which refuses anything else.
	check(!opens(root / "later/picture.png"), "a folder granted later is open before the grant");
	check(raven::brokered_open(root / "later/picture.png", O_RDONLY, 0) < 0, "the broker opens a path not granted");
	std::ofstream(root / "prefix/sandbox.conf") << "app-read C:\\Tools\\Editor.exe\t" << (root / "later/picture.png").string() << "\n";
	const int picture = raven::brokered_open(root / "later/picture.png", O_RDONLY, 0);
	check(picture >= 0, "the broker does not open a path granted later");
	char first = 0;
	check(::read(picture, &first, 1) == 1 && first == 'p', "the broker's file is not the granted one");
	::close(picture);
	check(raven::brokered_open(root / "later/picture.png", O_WRONLY, 0) < 0, "the broker opens a file granted for reading to be written");
	check(raven::brokered_open(root / "home/.ssh/id", O_RDONLY, 0) < 0, "the broker opens the file next to a grant");

	// A folder granted for writing later: the broker makes, renames and removes things in it, and nowhere else.
	check(raven::host_mkdir(root / "drafts/notes") != 0, "a folder is made where nothing is granted");
	std::ofstream(root / "prefix/sandbox.conf", std::ios::app) << "app-write C:\\Tools\\Editor.exe\t" << (root / "drafts").string() << "\n";
	check(raven::host_mkdir(root / "drafts/notes") == 0, "the broker does not make a folder in a folder granted later");
	check(raven::host_rename(root / "drafts/notes", root / "drafts/kept") == 0, "the broker does not rename in a folder granted later");
	check(raven::host_remove(root / "drafts/kept", true) == 0, "the broker does not remove from a folder granted later");
	check(!std::filesystem::exists(root / "drafts/kept"), "the folder the broker removed is still there");
	check(raven::host_remove(root / "home/.ssh/id", false) != 0, "the broker removes a file nothing grants");
	check(raven::host_rename(root / "later/picture.png", root / "drafts/picture.png") != 0, "the broker moves a file granted only for reading");

	// Abstract socket names outside are closed where the kernel scopes them; socket files stay reachable.
	check(reaches(file_address, file_length), "the confined runtime cannot reach a socket file");
	if (::syscall(SYS_landlock_create_ruleset, nullptr, 0, LANDLOCK_CREATE_RULESET_VERSION) >= 6)
		check(!reaches(abstract_address, abstract_length), "the confined runtime reaches an abstract socket outside");

	// The broker starts only the runtime's trusted programs.
	const auto started = raven::brokered_spawn({std::string(self, size_t(length)), "/bin/sh"}, {});
	check(started.first < 0, "the broker starts a program that is not the runtime's trusted one");
	// A runtime started inside the confinement opens a document with a Linux program of the prefix: its own broker is inside the
	// confinement, so the broker outside it starts the program, for the program that asked as for this one.
	std::ofstream(root / "prefix/sandbox.conf", std::ios::app) << "host-app Viewer\tviewer\n";
	const int channel = raven::host_broker_channel();
	check(channel >= 0, "the broker hands no channel to a runtime started inside the confinement");
	const pid_t inner = ::fork();
	if (inner == 0) {
		::fcntl(channel, F_SETFD, 0);
		const std::string tree = root.string(), handed = std::to_string(channel);
		::execl(self, self, "--inner", tree.c_str(), handed.c_str(), nullptr);
		std::_Exit(127);
	}
	int inner_status = 0;
	::waitpid(inner, &inner_status, 0);
	::close(channel);
	check(WIFEXITED(inner_status) && !WEXITSTATUS(inner_status), "the inner runtime failed");

	// Host bridges. A linked channel may probe and open them, not take the launch's policy; a frame cut short, or one that brings a
	// descriptor, is refused with that descriptor closed, and the broker goes on.
	const int early = raven::host_broker_channel();
	check(early >= 0, "the broker hands no channel for the bridge requests");
	check(ask_broker(early, "praven-sample") == std::pair<int64_t, int>(-1, EACCES), "a broker answers for a bridge before the launch's policy");
	check(ask_broker(early, "B") == std::pair<int64_t, int>(-1, EACCES), "a linked broker takes the launch's bridge policy");
	check(ask_broker(early, "p" + std::string(70000, 'a')) == std::pair<int64_t, int>(-1, EMSGSIZE), "the broker takes a request cut short");
	int ends[2];
	check(::pipe2(ends, O_CLOEXEC) == 0, "the test cannot make a pipe");
	check(ask_broker(early, "braven-sample", ends[1]) == std::pair<int64_t, int>(-1, EINVAL), "the broker takes a bridge open that brings a descriptor");
	::close(ends[1]);
	char nothing;
	check(::read(ends[0], &nothing, 1) == 0, "the broker keeps a descriptor that came with a bridge request");
	::close(ends[0]);
	check(ask_broker(early, "braven-sample") == std::pair<int64_t, int>(-1, EACCES), "the broker stopped serving after refused requests");
	// The launch's policy is read once: a declared name without a manifest is reserved and opens nothing, and a later sandbox.conf does
	// not change it. A linked broker forked after that shares it; one forked before keeps none.
	std::ofstream(root / "prefix/sandbox.conf") << "bridge raven-sample\n";
	raven::start_bridges(root / "prefix");
	check(raven::bridge_reserved(u"RAVEN-Sample") && !raven::bridge_reserved(u"raven-other"), "the launch reserves the wrong pipe names");
	check(raven::bridge_probe(u"raven-sample") == ENOENT, "a bridge without a manifest is not reported absent");
	check(raven::bridge_open(u"raven-sample") < 0 && errno == ENOENT, "a bridge without a manifest opens");
	std::ofstream(root / "prefix/sandbox.conf") << "bridge raven-later\n";
	raven::start_bridges(root / "prefix");
	check(raven::bridge_reserved(u"raven-sample") && !raven::bridge_reserved(u"raven-later"), "the launch's bridges change while it runs");
	const int later = raven::host_broker_channel();
	std::string names;
	check(later >= 0 && ask_broker(later, "p", -1, &names) == std::pair<int64_t, int>(1, 0) && names == std::string("raven-sample\0", 13),
		"a linked broker does not share the launch's bridges");
	check(ask_broker(later, "praven-sample") == std::pair<int64_t, int>(-1, ENOENT), "a linked broker reports a bridge without a route");
	check(ask_broker(early, "praven-sample") == std::pair<int64_t, int>(-1, EACCES), "a broker linked before the launch's policy answers for bridges");
	::close(later);
	::close(early);
	std::cout << "confined\n";
	return 0;
}
