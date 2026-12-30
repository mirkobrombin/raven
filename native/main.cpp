#include "pe/pe.h"
#include "pe/resources.h"
#include "pe/loaded_image.h"
#include "pe/module_set.h"
#ifdef RAVEN_NATIVE_CPU
#include "cpu/memory_heir.h"
#include "cpu/native_cpu.h"
#include "nt/providers.h"
#include "nt/loader.h"
#include "nt/paths.h"
#include "nt/launch.h"
#include "nt/actctx.h"
#include "nt/elevation.h"
#include "nt/registry.h"
#include "nt/restart.h"
#include "nt/snapshot.h"
#include "nt/tray_host.h"
#include "nt/apps.h"
#include "nt/confine.h"
#include "nt/msix.h"
#include "nt/link.h"
#include "nt/sandbox.h"
#include "nt/handle_channel.h"
#include "nt/text.h"
#include "nt/system_exports.h"
#include "nt/warm_host.h"
#include "nt/clock_calibration.h"
#ifdef RAVEN_OPENGL
#include "graphics/opengl_bridge.h"
#endif
#ifdef RAVEN_WAYLAND
#include "desktop/wayland.h"
#endif
#ifdef RAVEN_XCB
#include "desktop/xcb.h"
#endif
#endif

#include <algorithm>
#include <cctype>
#include <set>
#include <filesystem>
#include <charconv>
#include <chrono>
#include <string_view>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <stdexcept>
#include <tuple>

#ifdef RAVEN_NATIVE_CPU
// What the runtime frees once its process ended stays allocated: the kernel takes the memory back whole (raven::end_with_process).
void operator delete(void *block) noexcept
{
	if (raven::releasing_memory())
		std::free(block);
}

void operator delete(void *block, size_t) noexcept
{
	if (raven::releasing_memory())
		std::free(block);
}
#endif

static std::vector<uint8_t> read_file(const char *path)
{
	std::ifstream file(path, std::ios::binary | std::ios::ate);
	if (!file)
		throw std::runtime_error(std::string("cannot open PE file: ")+path);
	const auto size = file.tellg();
	if (size < 0 || size > 1024 * 1024 * 1024)
		throw std::runtime_error("PE file exceeds inspection size limit");
	std::vector<uint8_t> bytes(static_cast<size_t>(size));
	file.seekg(0);
	if (!file.read(reinterpret_cast<char *>(bytes.data()), size))
		throw std::runtime_error("cannot read PE file");
	return bytes;
}
// A mapped image may be as large as Windows runs one: its file offsets are 32-bit, and installers carry their payload after the image.
static raven::ModuleBytes map_module(const std::filesystem::path &path)
{
#ifdef RAVEN_NATIVE_CPU
	raven::warm_watch(path);
#endif
	auto bytes = raven::ModuleBytes::map(path);
	if (!bytes)
		throw std::runtime_error("cannot map PE file: " + path.string() + ": " + std::strerror(errno));
	if (std::span<const uint8_t>(*bytes).size() > 0xffffffffULL)
		throw std::runtime_error("PE file exceeds inspection size limit");
	return std::move(*bytes);
}

// A program the command line names: mapped, and copied only when it is a .NET image built for any CPU, whose header is widened to the form
// a 64-bit process loads.
static raven::ModuleBytes read_program(const char *path, bool widen)
{
	auto bytes = map_module(path);
	if (!widen)
		return bytes;
	const std::span<const uint8_t> view = bytes;
	try {
		if (const raven::PEImage image(view); image.is_64 || !image.il_only())
			return bytes;
	} catch (const std::runtime_error &) {
		// Whoever loads the image says what is wrong with it.
		return bytes;
	}
	std::vector<uint8_t> copy(view.begin(), view.end());
	return raven::widen_il_only_image(copy) ? raven::ModuleBytes(std::move(copy)) : std::move(bytes);
}
#ifdef RAVEN_NATIVE_CPU
static raven::ModuleBytes read_module(const std::filesystem::path &path)
{
	return map_module(path);
}

// A program started by another one leaves its whole exit code here for the parent; the host exit status keeps only its low byte.
static int exit_code_fd=-1;

static void leave_exit_code(uint32_t code)
{
	if (exit_code_fd>=0)
		[[maybe_unused]] const auto written=::pwrite(exit_code_fd,&code,sizeof code,0);
}

static int native_result(const raven::NativeResult &result,bool process_exit=false,bool inherited_stdio=false)
{
	if (result.stop==raven::NativeStop::exited) {
		const auto code=uint32_t(result.value);
		leave_exit_code(code);
		if (!inherited_stdio) std::cout << "Native process exited with status " << code << '\n';
		return !code ? 0 : (code & 0xff) ? int(code & 0xff) : 1;
	}
	if (result.stop == raven::NativeStop::returned) {
		if (!inherited_stdio) std::cout << "Native entry returned " << result.value << " (process initialization not implemented)\n";
		const auto code=uint32_t(result.value);
		if (process_exit)
			leave_exit_code(code);
		return !process_exit || !code ? 0 : (code & 0xff) ? int(code & 0xff) : 1;
	}
	if (result.stop == raven::NativeStop::syscall)
		std::cerr << "raven: unsupported guest syscall " << result.value;
	else if (result.stop == raven::NativeStop::timeout)
		std::cerr << "raven: native entry timed out";
	else if (result.stop == raven::NativeStop::api)
		std::cerr << "raven: unimplemented native process API";
	else if (result.stop == raven::NativeStop::exception)
		std::cerr << "raven: structured exception 0x" << std::hex << result.value << " (guest handler dispatch not implemented)";
	else {
		// What the parent of a program that crashed learns, as on Windows.
		if (process_exit)
			leave_exit_code(result.signal==SIGILL ? 0xc000001dU : result.signal==SIGFPE ? 0xc0000094U : result.signal==SIGTRAP ? 0x80000003U : 0xc0000005U);
		std::cerr << "raven: native guest fault signal " << result.signal;
	}
	std::cerr << " at 0x" << std::hex << result.instruction;
	if (result.stop == raven::NativeStop::fault && result.fault_address)
		std::cerr << " (address 0x" << result.fault_address << ")";
	std::cerr << '\n';
	return 1;
}

// The result of the process this runtime was started for, which is all it still has to say.
static int last_result(const raven::NativeResult &result, bool inherited_stdio)
{
	const int code = native_result(result, true, inherited_stdio);
	raven::leave_memory_to_heir();
	return code;
}
#endif

#include <cstdlib>
#include <cstdio>
#include <csignal>
#include <exception>
#include <execinfo.h>
#include <sched.h>

// With RAVEN_BACKTRACE set, an exception nothing catches shows where it came from, once: the abort that follows ends the process.
static void show_backtrace()
{
	void *frames[48];
	const int count = backtrace(frames, 48);
	backtrace_symbols_fd(frames, count, 2);
	std::signal(SIGABRT, SIG_DFL);
	std::abort();
}

// With RAVEN_BACKTRACE set, a fault of the runtime itself shows where it happened before the process ends with the signal. An abort
// counts too: the C library aborts the process when it finds its heap damaged.
static void show_fault(int signal)
{
	void *frames[48];
	const int count = backtrace(frames, 48);
	backtrace_symbols_fd(frames, count, 2);
	std::signal(signal, SIG_DFL);
	std::raise(signal);
}

// The time a run without a limit of its own may last, a century: every wait the runtime makes ends by then, and the time stays well
// within the steady clock's range wherever it is added to the present.
static constexpr std::chrono::milliseconds unlimited_run{std::chrono::hours(24 * 365 * 100)};

// raven --add-vst PLUGIN.vst3 [FOLDER]: the Linux VST 3 plugin that runs a Windows one under this Raven, a bundle of the same name in FOLDER
// (~/.vst3 by default, where Linux hosts look) holding raven-vst.so and the raven-bridge.conf that names the Windows plugin, the raven
// command and the prefix RAVEN_PREFIX names, if any (vst/plugin.cpp).
static int add_vst(int argc, char **argv)
{
	namespace fs = std::filesystem;
	if (argc < 3 || argc > 4) {
		std::cerr << "usage: raven --add-vst PLUGIN.vst3 [FOLDER]\n";
		return 2;
	}
	const auto runtime = fs::read_symlink("/proc/self/exe").parent_path();
	for (const auto *name : {"raven", "raven-vst.so", "raven-vsthost.exe"})
		if (!fs::is_regular_file(runtime / name)) {
			std::cerr << "raven: " << (runtime / name).string() << " is missing: this build has no VST 3 bridge\n";
			return 1;
		}
	std::error_code error;
	const auto plugin = fs::canonical(argv[2], error);
	const char *home = std::getenv("HOME");
	if (error || (argc < 4 && (!home || !*home))) {
		std::cerr << "raven: " << (error ? std::string(argv[2]) + " does not exist" : "HOME is not set; name a folder") << '\n';
		return 1;
	}
	const auto folder = fs::weakly_canonical(fs::absolute(argc > 3 ? fs::path(argv[3]) : fs::path(home) / ".vst3"));
	const auto name = plugin.stem().string();
	const auto bundle = folder / (name + ".vst3");
	if (std::mismatch(bundle.begin(), bundle.end(), plugin.begin(), plugin.end()).first == bundle.end()) {
		std::cerr << "raven: " << plugin.string() << " is in " << bundle.string() << "; name another folder\n";
		return 1;
	}
	fs::create_directories(bundle / "Contents" / "x86_64-linux", error);
	if (!error)
		fs::create_directories(bundle / "Contents" / "Resources", error);
	if (!error)
		fs::copy_file(runtime / "raven-vst.so", bundle / "Contents" / "x86_64-linux" / (name + ".so"), fs::copy_options::overwrite_existing, error);
	if (error) {
		std::cerr << "raven: cannot write " << bundle.string() << ": " << error.message() << '\n';
		return 1;
	}
	std::ofstream settings(bundle / "Contents" / "Resources" / "raven-bridge.conf");
	settings << "plugin=" << plugin.string() << "\nraven=" << (runtime / "raven").string() << '\n';
	if (const char *prefix = std::getenv("RAVEN_PREFIX"); prefix && *prefix)
		settings << "prefix=" << fs::weakly_canonical(fs::absolute(prefix)).string() << '\n';
	settings.close();
	if (!settings) {
		std::cerr << "raven: cannot write the settings of " << bundle.string() << '\n';
		return 1;
	}
	std::cout << bundle.string() << '\n';
	return 0;
}

int main(int argc, char **argv)
{
	// A Windows program keeps as many files, pipes and sockets open as it needs, far past the soft limit a session may start programs
	// with: the limit is raised as far as the hard limit lets it, for this process and every one it starts.
	if (rlimit files{}; ::getrlimit(RLIMIT_NOFILE, &files) == 0 && files.rlim_cur < files.rlim_max) {
		files.rlim_cur = files.rlim_max;
		::setrlimit(RLIMIT_NOFILE, &files);
	}
#ifdef RAVEN_NATIVE_CPU
	// The guest's clock is calibrated from here to when the guest starts.
	raven::clock_origin();
#endif
	if (std::getenv("RAVEN_BACKTRACE")) {
		// The first backtrace loads the unwinder, which allocates; a damaged heap must not stop the one taken at the fault.
		void *frame;
		backtrace(&frame, 1);
		std::set_terminate(show_backtrace);
		std::signal(SIGSEGV, show_fault);
		std::signal(SIGBUS, show_fault);
		std::signal(SIGABRT, show_fault);
	}
	// RAVEN_TRACE_FILE=path sends the diagnostics of every process, a child program's included, to its own file path.<pid>.
	if (const char *trace = std::getenv("RAVEN_TRACE_FILE")) {
		const auto name = std::string(trace) + "." + std::to_string(::getpid());
		if (!std::freopen(name.c_str(), "w", stderr))
			return 2;
		// A file is fully buffered once opened; diagnostics are read while the process runs, a line at a time.
		std::setvbuf(stderr, nullptr, _IOLBF, 0);
	}
	// The threads of a guest run in parallel unless RAVEN_SERIAL asks for one at a time, or the process may use only one processor: a
	// thread waiting in a served stub would then spin away the time of the host thread that answers it.
	if (cpu_set_t usable; !std::getenv("RAVEN_PARALLEL") && !std::getenv("RAVEN_SERIAL") &&
		(::sched_getaffinity(0, sizeof usable, &usable) != 0 || CPU_COUNT(&usable) > 1))
		::setenv("RAVEN_PARALLEL", "1", 1);
	const std::string mode = argc > 1 ? argv[1] : "";
	// The broker of a program starts this one, with the connection to the program.
	if (mode == "--serve-tray")
		return raven::serve_tray(3);
	if (mode == "--add-vst")
		return add_vst(argc, argv);
	// A restart of Windows: the moves and deletions installers left for it, then the programs that run once at the next logon.
	if (mode == "--reboot") {
		const auto done = raven::simulate_restart(raven::NativePrefix::from_environment(), std::filesystem::read_symlink("/proc/self/exe"));
		std::cout << "restarted: " << done << " pending operations and programs ran\n";
		return 0;
	}
	// Snapshots of the prefix: taken by hand, listed, and restored, the newest unless one is named.
	if (mode == "--snapshot-prefix" || mode == "--restore-prefix" || mode == "--list-snapshots") {
		const auto prefix = raven::NativePrefix::from_environment().root();
		try {
			if (mode == "--snapshot-prefix") {
				std::cout << raven::take_snapshot(prefix, argc > 2 ? argv[2] : "manual").filename().string() << '\n';
			} else if (mode == "--restore-prefix") {
				const auto kept = raven::restore_snapshot(prefix, argc > 2 ? std::optional<std::string>(argv[2]) : std::nullopt);
				std::cout << "restored; what the prefix held before is the snapshot " << kept.filename().string() << '\n';
			} else {
				for (const auto &snapshot : raven::list_snapshots(prefix))
					std::cout << snapshot.filename().string() << '\n';
			}
		} catch (const std::exception &failure) {
			std::cerr << "raven: " << failure.what() << '\n';
			return 1;
		}
		return 0;
	}
	// The programs installed in the prefix, each with what it owns; and the layer of one thrown away.
	if (mode == "--list-apps" || mode == "--discard-layer") {
		const auto prefix = raven::NativePrefix::from_environment().root();
		if (mode == "--list-apps") {
			for (const auto &app : raven::installed_apps(prefix))
				std::cout << app.id << '\n';
			return 0;
		}
		if (argc < 3 || !raven::discard_layer(prefix, argv[2])) {
			std::cerr << "raven: no installed program named " << (argc < 3 ? "" : argv[2]) << '\n';
			return 1;
		}
		std::cout << "discarded the layer of " << argv[2] << '\n';
		return 0;
	}
	const bool dump_image = mode == "--dump-image";
	const bool map_image = mode == "--map-image" || dump_image;
	const bool run_entry = mode == "--run-entry";
	const bool run_modules = mode == "--run-modules";
	const bool run_process = mode == "--run-process";
#ifdef RAVEN_NATIVE_CPU
	// The launcher asked a warm host for this start already; none listened, so one is left behind for the next.
	if (run_process)
		raven::start_warm_host(argc, argv);
#endif
	int first_file=3;
	// "none" is a program that runs for as long as it is used, as a plugin a host keeps loaded: the run has no limit of its own.
	const auto limit=[](std::string_view value) -> std::optional<std::chrono::milliseconds> {
		if (value=="none") return unlimited_run;
		uint64_t milliseconds=0;
		const auto parsed=std::from_chars(value.data(),value.data()+value.size(),milliseconds);
		if (parsed.ec!=std::errc{} || parsed.ptr!=value.data()+value.size() || milliseconds<1 || milliseconds>86400000) return std::nullopt;
		return std::chrono::milliseconds(milliseconds);
	};
	// A program runs until it ends, as on Windows. --timeout-ms gives one run a limit, and RAVEN_TIMEOUT_MS every run that names none,
	// as the test suite does.
	auto timeout=unlimited_run;
	if (const char *value=std::getenv("RAVEN_TIMEOUT_MS")) {
		const auto given=limit(value);
		if (!given) {
			std::cerr << "raven: RAVEN_TIMEOUT_MS must be 1..86400000 milliseconds or none\n";
			return 2;
		}
		timeout=*given;
	}
	bool wayland=false,x11=false;
	bool inherited_stdio=false;
	// A program started by another one carries the command line and the directory its parent chose.
	std::optional<std::string> command_line_text, directory_text, app_user_model_id, activation_uri;
	int environment_fd=-1,suspended_fd=-1,inherit_fd=-1,startup_fd=-1,handle_channel_fd=-1,guest_error_fd=2;
	bool elevated=false,noninteractive=false;
	std::string parent_identity;
	for (bool more=run_process;more && argc>first_file;) {
		const std::string_view option=argv[first_file];
		if (option.starts_with("--timeout-ms=")) {
			const auto given=limit(option.substr(13));
			if (!given) {
				std::cerr << "raven: native timeout must be 1..86400000 milliseconds or none\n";
				return 2;
			}
			timeout=*given;
		}
		else if (option=="--desktop=wayland") { wayland=true; x11=false; }
		else if (option=="--desktop=x11") { x11=true; wayland=false; }
		else if (option=="--stdio=inherit") inherited_stdio=true;
		else if (option.starts_with("--command-line=")) command_line_text=std::string(option.substr(15));
		else if (option.starts_with("--directory=")) directory_text=std::string(option.substr(12));
		else if (option.starts_with("--app-user-model-id=")) app_user_model_id=std::string(option.substr(20));
		else if (option.starts_with("--activation-uri=")) activation_uri=std::string(option.substr(17));
		else if (option.starts_with("--environment-fd=")) environment_fd=std::atoi(std::string(option.substr(17)).c_str());
		else if (option.starts_with("--suspended-fd=")) {
			suspended_fd=std::atoi(std::string(option.substr(15)).c_str());
			::fcntl(suspended_fd,F_SETFD,FD_CLOEXEC);
		}
		else if (option.starts_with("--console-fd=")) {
			// The terminal of a pseudo console becomes this process's own, in a session that leaves the creator's.
			const int terminal=std::atoi(std::string(option.substr(13)).c_str());
			::setsid();
			if (::ioctl(terminal,TIOCSCTTY,0)) std::cerr << "raven: --console-fd does not name a free terminal\n";
			::close(terminal);
		}
		else if (option.starts_with("--inherit-fd=")) inherit_fd=std::atoi(std::string(option.substr(13)).c_str());
		else if (option.starts_with("--startup-fd=")) startup_fd=std::atoi(std::string(option.substr(13)).c_str());
		else if (option.starts_with("--handle-channel-fd=")) handle_channel_fd=std::atoi(std::string(option.substr(20)).c_str());
		else if (option.starts_with("--host-broker-fd=")) raven::adopt_host_broker(std::atoi(std::string(option.substr(17)).c_str()));
		// Memory the program starting the runtime shares with the Windows program, which maps it through ravenhost.dll's RavenLinkMap.
		else if (option.starts_with("--link-fd=")) {
			if (!raven::adopt_link(std::atoi(std::string(option.substr(10)).c_str()))) {
				std::cerr << "raven: --link-fd must name a descriptor of shared memory\n";
				return 2;
			}
		}
		else if (option.starts_with("--diagnostics-fd=")) {
			// The runtime's own messages go where the parent runtime writes its own; the program's standard error moves out of their way
			// to a descriptor of its own, so nothing the runtime says ever lands in a pipe the program reads.
			// RAVEN_TRACE_FILE already gave this process a file of its own, which the parent's descriptor would replace.
			const int diagnostics=std::atoi(std::string(option.substr(17)).c_str());
			if (!std::getenv("RAVEN_TRACE_FILE")) {
				const int moved=::fcntl(2,F_DUPFD_CLOEXEC,64);
				if (moved>=0 && ::dup2(diagnostics,2)==2) guest_error_fd=moved;
				else if (moved>=0) ::close(moved);
			}
			::close(diagnostics);
		}
#ifdef RAVEN_NATIVE_CPU
		else if (option.starts_with("--exit-code-fd=")) {
			exit_code_fd=std::atoi(std::string(option.substr(15)).c_str());
			::fcntl(exit_code_fd,F_SETFD,FD_CLOEXEC);
		}
#endif
		// Host paths the sandbox grants, and the programs whose own grants reach this one, carried from the runtime that started this one.
		else if (option.starts_with("--grant-read=")) raven::sandbox().grant(std::string(option.substr(13)),false);
		else if (option.starts_with("--grant-write=")) raven::sandbox().grant(std::string(option.substr(14)),true);
		else if (option.starts_with("--grant-program=")) raven::sandbox().add_creator(raven::from_utf8(option.substr(16)));
		else if (option.starts_with("--parent-program=")) raven::sandbox().set_parent(raven::from_utf8(option.substr(17)));
		else if (option.starts_with("--parent-identity=")) parent_identity=std::string(option.substr(18));
		else if (option=="--elevated") elevated=true;
		else if (option=="--noninteractive") noninteractive=true;
		else more=false;
		if (more) ++first_file;
	}
	// What programs it starts inherit: how long they may run and which window system they use.
	const auto pass_options=[&] {
		std::string options="--timeout-ms="+(timeout==unlimited_run ? std::string("none") : std::to_string(timeout.count()));
		if (wayland) options+=" --desktop=wayland";
		if (x11) options+=" --desktop=x11";
		setenv("RAVEN_CHILD_OPTIONS",options.c_str(),1);
	};
	if (run_process) pass_options();
	const bool bind_imports = mode == "--bind-imports";
	int last_file=argc;
	if (run_process)
		for (int i=first_file;i<argc;++i)
			if (std::string_view(argv[i])=="--") { last_file=i;break; }
	const bool inspect = mode == "--inspect" || mode == "--inspect-imports" || mode == "--inspect-exports" ||
		mode == "--inspect-delay-imports" || mode == "--inspect-resources";
	const bool valid = (inspect && argc == 3) || (map_image && (argc == 3 || argc == 4)) ||
		(run_entry && argc == 4 && std::string(argv[2]) == "--execution=native") || (bind_imports && argc >= 3) ||
		((run_modules || run_process) && last_file > first_file && std::string(argv[2]) == "--execution=native");
	if (!valid) {
		std::cerr << "Usage: raven --inspect|--inspect-imports|--inspect-exports|--inspect-delay-imports|--inspect-resources program.exe\n"
			<< "       raven --map-image|--dump-image program.exe [base-address]\n"
			<< "       raven --bind-imports program.exe dependency.dll ...\n"
			<< "       raven --run-entry --execution=native fixture.exe\n"
			<< "       raven --run-modules --execution=native fixture.exe dependency.dll ...\n"
			<< "       raven --run-process --execution=native [--timeout-ms=N|none] [--desktop=wayland|--desktop=x11] [--stdio=inherit] program.exe [dependency.dll ...] [-- guest-argument ...]\n"
			<< "Complete Windows process initialization is not implemented yet.\n";
		return 2;
	}
	try {
		if (bind_imports || run_modules || run_process) {
			// The modules live until the process ends: freeing their tens of thousands of export names one by one only delays the exit,
			// and the system takes the memory back at once. Held by a static pointer, they stay reachable for leak checks.
			static raven::ModuleSet *const kept_modules = new raven::ModuleSet;
			auto &modules = *kept_modules;
			raven::add_component_fallbacks(modules);
			raven::PEModule *entry = nullptr;
			for (int i = (run_modules || run_process) ? first_file : 2; i < last_file; ++i) {
				auto bytes = read_program(argv[i], !entry && run_process);
				auto &module = modules.add(std::filesystem::path(argv[i]).filename().string(), std::move(bytes));
				if (!entry) {
					entry = &module;
					// A program runs elevated when its manifest asks for it or when the process that started it is elevated.
					raven::set_process_elevated(elevated || raven::manifest_requests_elevation(module.image, std::filesystem::path(argv[i]).filename().string()));
					// The Windows Installer server, which msiexec runs as with -Embedding, works in the services' session, and so do the
					// custom actions it starts.
					auto program = std::filesystem::path(argv[i]).filename().string();
					for (auto &character : program)
						if (character >= 'A' && character <= 'Z')
							character = char(character + ('a' - 'A'));
					raven::set_process_noninteractive(noninteractive || (program == "msiexec.exe" && command_line_text &&
						command_line_text->find("-Embedding") != std::string::npos));
					// RAVEN_PARALLEL_PROGRAM runs only the named program's threads in parallel; each program it starts decides again.
					if (const char *parallel = std::getenv("RAVEN_PARALLEL_PROGRAM")) {
						std::string wanted = parallel;
						for (auto &character : wanted)
							if (character >= 'A' && character <= 'Z')
								character = char(character + ('a' - 'A'));
						if (program == wanted)
							::setenv("RAVEN_PARALLEL", "1", 1);
						else
							::unsetenv("RAVEN_PARALLEL");
					}
				}
			}
			if (run_modules || run_process) {
#ifdef RAVEN_NATIVE_CPU
				const auto bootstrap = std::filesystem::read_symlink("/proc/self/exe").parent_path() / "raven-bootstrap";
				if (run_process) {
					// The control panel and the file dialog of the prefix's system folders run from the runtime's own folder, as a program started
					// by another one does (start_program): the prefix's copy may have been replaced.
					static std::string runtime_program;
					{
						const auto file=std::filesystem::absolute(argv[first_file]).lexically_normal();
						auto name=file.filename().string(), folder=file.parent_path().filename().string();
						for (auto *text : {&name,&folder})
							for (auto &character : *text) character=char(std::tolower(static_cast<unsigned char>(character)));
						const auto prefix_root=std::filesystem::absolute(raven::NativePrefix::from_environment().root()).lexically_normal();
						if ((name=="control.exe" || name=="raven-picker.exe") && (folder=="system32" || folder=="syswow64") &&
							file.string().starts_with(prefix_root.string()+"/")) {
							const auto runtime=std::filesystem::read_symlink("/proc/self/exe").parent_path();
							runtime_program=((folder=="syswow64" ? runtime/"x86" : runtime)/name).string();
							argv[first_file]=runtime_program.data();
						}
					}
					const auto directory = std::filesystem::absolute(argv[first_file]).parent_path();
					const raven::NativePrefix prefix=raven::NativePrefix::from_environment();
					// What the program may reach of the host: the prefix's own grants, and for a program started from the host its folder and the
					// host paths on its command line, as the person running it handed them over. A program another one started gets no more than
					// its creator had.
					// The runtime's control panel and file dialog, run from the runtime's own folder, are trusted.
					{
						const auto runtime=std::filesystem::read_symlink("/proc/self/exe").parent_path();
						std::error_code error;
						const auto image=std::filesystem::canonical(argv[first_file],error);
						const auto name=image.filename().string();
						const bool trusted=!error && (image.parent_path()==runtime || image.parent_path()==runtime/"x86") &&
							(name=="control.exe" || name=="raven-picker.exe");
						raven::sandbox().set_trusted(trusted);
						// A trusted program goes by the name it has in the prefix's system folder.
						raven::sandbox().set_program(trusted ? (image.parent_path()==runtime ? u"C:\\Windows\\System32\\" : u"C:\\Windows\\SysWOW64\\")+raven::from_utf8(name) :
							raven::NativePaths(prefix).dos(std::filesystem::absolute(argv[first_file])));
					}
					raven::sandbox().load(prefix.root());
					raven::sandbox().allow_system_reading();
					if (handle_channel_fd<0 && !command_line_text) {
						// A folder the program knows by its name on drive Z is granted; one on a drive of the prefix is the program's already. The
						// prefix's own folder holds the grants and the registry, which no program is handed.
						const auto root=std::filesystem::absolute(prefix.root()).lexically_normal().string()+"/";
						const auto folder=directory.lexically_normal().string();
						if (!folder.starts_with(root) || (folder!=root && raven::NativePaths(prefix).dos(directory).starts_with(u"Z:")))
							raven::sandbox().grant(directory,true);
						for (int i=last_file+1;i<argc;++i) {
							std::string text=argv[i];
							if (text.size()>2 && (text[0]=='Z' || text[0]=='z') && text[1]==':') {
								text=text.substr(2);
								std::replace(text.begin(),text.end(),'\\','/');
							}
							std::error_code error;
							if (text.starts_with("/") && std::filesystem::exists(text,error)) raven::sandbox().hand_over(text);
						}
					}
					// The system's own programs, libraries and tables the runtime ships, in the system directory of each width as Windows has them; a
					// copy that is missing or differs from the runtime's is put back.
					{
						const auto runtime = std::filesystem::read_symlink("/proc/self/exe").parent_path();
						for (const auto &[from, folder] : {std::pair{runtime, "system32"}, std::pair{runtime / "x86", "syswow64"}})
							for (const char *program : {"cmd.exe", "msiexec.exe", "regsvr32.exe", "control.exe", "raven-picker.exe", "dism.exe", "fondue.exe", "regedit.exe", "mscoree.dll", "riched20.dll",
									"msftedit.dll", "l_intl.nls", "find.exe", "findstr.exe", "more.com", "sort.exe", "where.exe", "xcopy.exe", "attrib.exe",
									"timeout.exe", "choice.exe", "whoami.exe", "hostname.exe", "tasklist.exe", "taskkill.exe", "reg.exe", "rundll32.exe", "cscript.exe",
									"wscript.exe", "hh.exe", "mshta.exe", "sc.exe", "net.exe", "net1.exe", "netsh.exe", "icacls.exe", "cacls.exe",
									"schtasks.exe", "wmic.exe", "ping.exe", "ipconfig.exe", "shutdown.exe", "expand.exe",
									"notepad.exe", "explorer.exe", "winver.exe", "systeminfo.exe", "wusa.exe", "svchost.exe",
									"trustedinstaller.exe"}) {
								std::error_code error;
								// The 64-bit Registry Editor, help viewer and Explorer live in the Windows folder itself, and Notepad there as well.
								const std::string_view name(program);
								const bool notepad = name == "notepad.exe", wide = std::string_view(folder) == "system32";
								// The Windows Modules Installer is 64-bit alone, in the folder of servicing.
								const bool servicing = name == "trustedinstaller.exe";
								if (servicing && !wide)
									continue;
								const bool windows_folder = wide && (name == "regedit.exe" || name == "hh.exe" || name == "explorer.exe");
								const auto source_file = from / program, windows = prefix.root() / "drive_c" / "windows";
								// Every start looks at each of these files, so each is asked about once.
								struct stat ours{};
								if (::stat(source_file.c_str(), &ours))
									continue;
								const auto put_back = [&](const std::filesystem::path &target) {
									struct stat theirs{};
									if (!::stat(target.c_str(), &theirs) && theirs.st_size == ours.st_size &&
										std::tie(theirs.st_mtim.tv_sec, theirs.st_mtim.tv_nsec) >= std::tie(ours.st_mtim.tv_sec, ours.st_mtim.tv_nsec))
										return;
									std::filesystem::copy_file(source_file, target, std::filesystem::copy_options::overwrite_existing, error);
								};
								if (windows_folder || (notepad && wide))
									put_back(windows / program);
								if (servicing) {
									std::filesystem::create_directories(windows / "servicing", error);
									put_back(windows / "servicing" / "TrustedInstaller.exe");
								} else if (!windows_folder)
									put_back(windows / folder / program);
							}
						// The Linux programs the prefix exposes, each a bridge in C:\Program Files\Raven\Host; a bridge no longer exposed goes.
						{
							const auto bridges = prefix.root() / "drive_c" / "Program Files" / "Raven" / "Host";
							std::vector<std::string> wanted;
							std::error_code error;
							for (const auto &app : raven::sandbox().host_apps()) {
								if (app.name.find_first_of("/\\:*?\"<>|") != std::string::npos || app.name.find_first_not_of(". ") == std::string::npos)
									continue;
								std::string name = app.name + ".exe";
								std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return char(std::tolower(c)); });
								wanted.push_back(name);
								const auto target = bridges / (app.name + ".exe");
								std::filesystem::create_directories(bridges, error);
								if (!std::filesystem::exists(target, error) || std::filesystem::file_size(target, error) != std::filesystem::file_size(runtime / "raven-host.exe", error))
									std::filesystem::copy_file(runtime / "raven-host.exe", target, std::filesystem::copy_options::overwrite_existing, error);
							}
							for (const auto &entry : std::filesystem::directory_iterator(bridges, error)) {
								std::string name = entry.path().filename().string();
								std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return char(std::tolower(c)); });
								if (name.ends_with(".exe") && std::find(wanted.begin(), wanted.end(), name) == wanted.end())
									std::filesystem::remove(entry.path(), error);
							}
						}
						// The desktop's entries for the addresses the prefix takes from it, written again at each start: the runtime may have moved.
						if (handle_channel_fd < 0 && !std::getenv("RAVEN_PREFIX_SETUP"))
							raven::sandbox().publish_links();
						// The classes the runtime's components serve are registered in the prefix, as Windows ships them registered: regsvr32 runs
						// for each width when the components changed since the prefix last registered them. The runs themselves skip this step.
						const char *servers[] = {"oleaut32.dll", "msxml3.dll", "windowscodecs.dll", "mlang.dll", "propsys.dll"};
						std::string stamp;
						for (const auto &from : {runtime, runtime / "x86"})
							for (const char *server : servers) {
								std::error_code error;
								const auto file = from / server;
								if (std::filesystem::exists(file, error))
									stamp += file.string() + " " + std::to_string(std::filesystem::file_size(file, error)) + " " +
										std::to_string(std::filesystem::last_write_time(file, error).time_since_epoch().count()) + "\n";
							}
						const auto marker = prefix.root() / "drive_c" / "windows" / "raven-registered.txt";
						std::string recorded;
						if (std::ifstream input(marker); input)
							recorded.assign(std::istreambuf_iterator<char>(input), {});
						// Children use the prefix preparation already attempted by the process that started them.
						if (handle_channel_fd < 0 && !std::getenv("RAVEN_PREFIX_SETUP") && !stamp.empty() && stamp != recorded) {
							// The prefix counts as registered only when every registration succeeded; a failed one is tried again next time.
							bool registered = true;
							for (const char *folder : {"system32", "syswow64"}) {
								const auto program = prefix.root() / "drive_c" / "windows" / folder / "regsvr32.exe";
								if (!std::filesystem::exists(program))
									continue;
								for (const char *server : servers) {
									const pid_t child = ::fork();
									if (child == 0) {
										::setenv("RAVEN_PREFIX_SETUP", "1", 1);
										// Setup is quiet: only a failure says anything, on standard error.
										if (const int quiet = ::open("/dev/null", O_WRONLY | O_CLOEXEC); quiet >= 0)
											::dup2(quiet, 1);
										const std::string self = std::filesystem::read_symlink("/proc/self/exe").string(), path = program.string();
										::execl(self.c_str(), self.c_str(), "--run-process", "--execution=native", "--timeout-ms=60000", path.c_str(), "--", "/s",
											server, static_cast<char *>(nullptr));
										::_exit(127);
									}
									int status = 0;
									if (child > 0)
										while (::waitpid(child, &status, 0) < 0 && errno == EINTR) {}
									registered = registered && child > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
								}
							}
							if (registered)
								std::ofstream(marker) << stamp;
						}
					}
					// Before an installation the prefix is kept as a snapshot, which `raven --restore-prefix` brings back: for a program that looks
					// like an installer and that no other program started. The ten newest of these snapshots are kept.
					const bool started_alone = !command_line_text && handle_channel_fd < 0;
					const auto program_name = std::filesystem::path(argv[first_file]).filename().string();
					const bool installing = started_alone && !std::getenv("RAVEN_PREFIX_SETUP") && !std::getenv("RAVEN_NO_SNAPSHOT") &&
						raven::installer_like(entry->image, program_name);
					std::function<void()> before_start;
					if (installing) {
						std::vector<std::string_view> arguments(argv + std::min(last_file + 1, argc), argv + argc);
						const auto stem = raven::installation_name(program_name, arguments);
						// Whether a step of the snapshot was done; says why not.
						const auto snapshot = [](const auto &step) {
							try {
								step();
								return true;
							} catch (const std::exception &failure) {
								std::cerr << "raven: no snapshot of the prefix before the installation: " << failure.what() << '\n';
								return false;
							}
						};
						raven::BegunSnapshot begun;
						bool unfinished = snapshot([&] { begun = raven::begin_snapshot(prefix.root(), "install-" + stem); });
						// What the installation made belongs to the program it installed: once the installer and every program it started have
						// ended, the prefix is compared with the snapshot. This process waits for them, and the installer runs in a child, which
						// makes its process while the snapshot is finished here and lets nothing of it run before the pipe says it is.
						int gate[2]{-1, -1};
						if (unfinished && ::prctl(PR_SET_CHILD_SUBREAPER, 1) == 0 && ::pipe2(gate, O_CLOEXEC) == 0) {
							const pid_t installer = ::fork();
							::close(gate[installer == 0 ? 1 : 0]);
							// The programs the installer starts, the setup it unpacks among them, install with it.
							if (installer == 0) {
								::setenv("RAVEN_INSTALLATION", "1", 1);
								raven::warm_alone();
								unfinished = false;
								before_start = [ready = gate[0]] {
									char byte;
									while (::read(ready, &byte, 1) < 0 && errno == EINTR) {}
									::close(ready);
								};
							}
							if (installer > 0) {
								std::filesystem::path before;
								snapshot([&] { before = raven::finish_snapshot(begun); });
								::close(gate[1]);
								std::optional<raven::InstallationRecord> record;
								const auto recording = [](const auto &step) {
									try {
										step();
									} catch (const std::exception &failure) {
										std::cerr << "raven: the installation was not recorded: " << failure.what() << '\n';
									}
								};
								recording([&] {
									raven::prune_snapshots(prefix.root(), "-install-", 10);
									if (!before.empty())
										record.emplace(prefix.root(), before);
								});
								int status = 0, code = 1;
								for (;;) {
									const pid_t ended = ::waitpid(-1, &status, 0);
									if (ended < 0) {
										if (errno == EINTR)
											continue;
										break;
									}
									if (ended == installer)
										code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
								}
								recording([&] {
									if (!record)
										return;
									const auto app = record->finish(stem);
									if (!app.id.empty())
										std::cerr << "raven: recorded the installation of " << app.id << '\n';
								});
								raven::leave_memory_to_heir();
								return code;
							}
							if (installer < 0)
								::close(gate[1]);
						}
						if (unfinished) {
							::prctl(PR_SET_CHILD_SUBREAPER, 0);
							snapshot([&] { raven::finish_snapshot(begun); });
						}
					}
					// Every program takes the identity of its own executable: the program an installation recorded, or for one nothing installed
					// the identity of the program that started it, or the executable itself. What it changes outside what it owns goes to its
					// own layer. An installer and the programs it starts install, the runtime's own programs and the system's serve every
					// program, and none of them has one.
					{
						const auto runtime = std::filesystem::read_symlink("/proc/self/exe").parent_path();
						std::error_code error;
						const auto image = std::filesystem::canonical(argv[first_file], error);
						const bool own = !error && (image.parent_path() == runtime || image.parent_path().parent_path() == runtime);
						if (!installing && !own && !raven::sandbox().trusted() && !std::getenv("RAVEN_PREFIX_SETUP") && !std::getenv("RAVEN_INSTALLATION"))
							if (auto app = raven::identity_of(prefix.root(), std::filesystem::absolute(argv[first_file]), parent_identity))
								raven::app_layer().set(prefix.root(), std::move(*app));
					}
					// The runtime is confined, with the programs it starts, before the guest process exists: a program started from the host,
					// unless it is one of the runtime's trusted programs, which see the whole host. A host kept warm for the next start is not:
					// each start forked from it confines itself, with a broker of its own.
					if (started_alone && !raven::sandbox().trusted() && !std::getenv("RAVEN_PREFIX_SETUP")) {
						const auto root = std::filesystem::absolute(prefix.root()).lexically_normal();
						raven::warm_once([root] { raven::keep_brokers(root); });
						raven::warm_defer([root,
							abstract = x11 || (!std::getenv("WAYLAND_DISPLAY") && std::getenv("DISPLAY"))] { raven::confine(root, abstract); });
					}
					// The registry takes as long to read as the libraries do, so it is read beside them.
					raven::NativeRegistry::read_ahead(prefix.registry_file());
					// The libraries installed for every program, in the system directory of the program's width.
					const auto system_directory = prefix.root() / "drive_c" / "windows" / (entry->image.is_64 ? "system32" : "syswow64");
					const bool in_system_directory = raven::is_system_directory(raven::NativePaths(prefix), directory);
					// The program's own manifest names the side-by-side assemblies its libraries come from; it is read from the file, as the
					// first libraries are found before the process exists.
					{
						std::string manifest;
						for (const auto &resource : entry->image.resources(24))
							if (resource.name == raven::ResourceKey{uint32_t(1)} && resource.size < 1024 * 1024) {
								const auto bytes = entry->image.file_span(resource.data_address, resource.size);
								manifest.assign(reinterpret_cast<const char *>(bytes.data()), bytes.size());
								break;
							}
						raven::activation_contexts().prepare(prefix.root() / "drive_c" / "windows" / "WinSxS" / "Manifests", entry->image.is_64, manifest,
							std::filesystem::absolute(argv[first_file]).parent_path());
					}
					// A library of the other width is passed over, as the Windows loader goes on searching past it.
					// The files of a folder by their lowercase names, read again only when the folder changes (its modification time moves with
					// every file made, removed or renamed in it): a program's folder full of libraries is otherwise read once for each of them.
					struct Listing {
						timespec changed{};
						std::map<std::string, std::vector<std::filesystem::path>, std::less<>> files;
					};
					auto listings = std::make_shared<std::pair<std::mutex, std::map<std::filesystem::path, Listing>>>();
					// The entries of a folder that carry a name, whatever its case.
					const auto listed = [listings](const std::filesystem::path &folder, std::string_view name) {
						std::vector<std::filesystem::path> matches;
						raven::warm_watch(folder);
						struct stat status{};
						if (::stat(folder.c_str(), &status) != 0)
							return matches;
						{
							std::lock_guard lock(listings->first);
							auto &listing = listings->second[folder];
							if (listing.files.empty() || listing.changed.tv_sec != status.st_mtim.tv_sec || listing.changed.tv_nsec != status.st_mtim.tv_nsec) {
								listing.files.clear();
								listing.changed = status.st_mtim;
								std::error_code error;
								for (std::filesystem::directory_iterator walk(folder, error), end; walk != end; walk.increment(error)) {
									auto filename = walk->path().filename().string();
									for (auto &character : filename)
										if (character >= 'A' && character <= 'Z')
											character = static_cast<char>(character + ('a' - 'A'));
									listing.files[std::move(filename)].push_back(walk->path());
								}
							}
							if (const auto found = listing.files.find(name); found != listing.files.end())
								matches = found->second;
						}
						return matches;
					};
					const auto find_file = [&, listed](std::filesystem::path folder, std::string_view name) {
						std::optional<std::filesystem::path> selected;
						// A name with folders in it, as an import that names Core/Activation64.dll, is looked for below the folder.
						for (auto slash = name.find('/'); slash != name.npos; slash = name.find('/')) {
							std::optional<std::filesystem::path> below;
							for (const auto &path : listed(folder, name.substr(0, slash))) {
								std::error_code error;
								if (std::filesystem::is_directory(path, error))
									below = path;
							}
							if (!below)
								return selected;
							folder = *below;
							name.remove_prefix(slash + 1);
						}
						for (const auto &path : listed(folder, name)) {
							std::error_code error;
							if (!std::filesystem::is_regular_file(path, error))
								continue;
							if (selected)
								throw std::runtime_error("ambiguous case-insensitive DLL filename");
							selected = path;
						}
						if (selected) {
							try {
								if (raven::PEImage(read_module(*selected)).is_64 != entry->image.is_64)
									selected.reset();
							} catch (const std::exception &) {
								selected.reset();
							}
						}
						return selected;
					};
					// The last places the standard search order looks, the current directory and the folders of PATH, as host folders; they are
					// known once the program's launch is (below), before its libraries are loaded.
					std::vector<std::filesystem::path> later_folders;
					// The components for 32-bit programs are the same libraries built for 32 bits, in a directory beside the runtime.
					const auto component_directory = std::filesystem::read_symlink("/proc/self/exe").parent_path() / (entry->image.is_64 ? "" : "x86");
					// The components every program gets are made ready beside this thread, the last it adds first, so that the two meet halfway;
					// those of graphical programs too when the program itself asks for the window manager.
					if (cpu_set_t usable; ::sched_getaffinity(0, sizeof usable, &usable) != 0 || CPU_COUNT(&usable) > 1) {
						const bool graphical = std::any_of(entry->imports.begin(), entry->imports.end(), [](const auto &symbol) {
							return ::strcasecmp(symbol.module.c_str(), "user32.dll") == 0;
						});
						std::vector<std::pair<std::string, std::filesystem::path>> files;
						if (entry->image.is_64)
							files.emplace_back("ucrtbase.dll", component_directory / "ucrtbase.dll");
						else
							files = {{"raven-rtl32.dll", component_directory / "raven-rtl32.dll"},
								{"ucrtbase.dll", component_directory.parent_path() / "ucrtbase32.dll"}};
						for (const char *file : {"raven-ntdll.dll", "raven-crypt32.dll", "raven-msacm32.dll", "raven-winmm.dll", "oleaut32.dll"})
							files.emplace_back(file, component_directory / file);
						if (graphical)
							for (const char *file : {"raven-storage.dll", "raven-shell.dll", "raven-user32.dll", "comctl32.dll"})
								files.emplace_back(file, component_directory / file);
						raven::prepare_modules(std::move(files));
					}
					// An app of a package looks for its libraries in its package graph first: its own package, then the packages it depends on.
					std::vector<std::filesystem::path> package_graph;
					if (app_user_model_id)
						if (const auto app = raven::find_msix_application(prefix, raven::from_utf8(*app_user_model_id)))
							package_graph = raven::msix_package_graph(prefix, *app);
					const auto source = [&](std::string_view name) -> std::optional<raven::ModuleBytes> {
#ifdef RAVEN_OPENGL
						if (raven::OpenGLBridge::enabled() && name == "opengl32.dll") return std::nullopt;
#endif
						// The Windows Installer, the libraries it installs with and remote procedure calls are the runtime's components, whatever copies a program
						// ships or an installer leaves in the system directory.
						if (std::find(std::begin(raven::runtime_components), std::end(raven::runtime_components), name) != std::end(raven::runtime_components))
							if (const auto component = component_directory / name; std::filesystem::exists(component))
								return read_module(component.c_str());
						// So is the C runtime, whose other libraries need what a copy a program ships lacks. A 32-bit program gets the 32-bit build.
						if (name == "ucrtbase.dll")
							if (const auto component = std::filesystem::read_symlink("/proc/self/exe").parent_path() / (entry->image.is_64 ? "ucrtbase.dll" : "ucrtbase32.dll");
								std::filesystem::exists(component))
								return read_module(component.c_str());
						// A library an assembly of the context in effect declares comes from that assembly's folder before any other place, as
						// Windows redirects it.
						if (const auto folder = raven::activation_contexts().library_folder(name))
							if (const auto redirected = find_file(*folder, name))
								return read_module(redirected->c_str());
						std::optional<std::filesystem::path> selected;
						const auto system_names = raven::system_library_names();
						const bool system = std::find(system_names.begin(), system_names.end(), name) != system_names.end();
						for (const auto &folder : package_graph)
							if (!selected)
								selected = find_file(folder, name);
						if (!selected && !(system && in_system_directory))
							selected = find_file(directory, name);
						if (!selected && (name == "opengl32.dll" || name == "glu32.dll" || name == "libgallium_wgl.dll" || name == "libglapi.dll"))
							if (const char *graphics = std::getenv("RAVEN_OPENGL_DIRECTORY"))
								selected = find_file(graphics, name);
						// The runtime's own components are found beside the runtime when the program does not ship them.
						// A 64-bit program built against msvcrt.dll gets the C runtime component as that library too: a runtime of its own, as
						// msvcrt is beside ucrtbase on Windows.
						if (!selected && name=="msvcrt.dll" && entry->image.is_64) {
							const auto component = std::filesystem::read_symlink("/proc/self/exe").parent_path() / "ucrtbase.dll";
							if (std::filesystem::exists(component))
								return read_module(component.c_str());
						}
						// The common controls, DirectSound and DirectInput resolve to the runtime's components when the program does not ship its
						// own, however late it loads them.
						if (!selected && std::find(std::begin(raven::fallback_components), std::end(raven::fallback_components), name) !=
							std::end(raven::fallback_components))
							if (const auto component = component_directory / name; std::filesystem::exists(component))
								return read_module(component.c_str());
						if (!selected)
							if (const auto component = raven::graphics_component(name, entry->image.is_64))
								return read_module(component->c_str());
						if (!selected)
							if (const auto component = raven::configured_d3d_library(name, entry->image.is_64))
								return read_module(component->c_str());
						// Then the system directory, where installers put the libraries programs share. The system's own libraries are the
						// runtime's whatever files there carry their names.
						if (!selected && !system) {
							selected = find_file(system_directory, name);
							for (const auto &folder : later_folders)
								if (!selected)
									selected = find_file(folder, name);
						}
						if (!selected && std::find(std::begin(raven::versioned_components), std::end(raven::versioned_components), name) !=
							std::end(raven::versioned_components))
							if (const auto component = component_directory / name; std::filesystem::exists(component))
								return read_module(component.c_str());
						if (!selected)
							return std::nullopt;
						return read_module(selected->c_str());
					};
					const auto debug=[](std::span<const uint8_t> message) {
						std::cerr << "guest debug: ";
						for (const auto byte : message) {
							if ((byte>=32 && byte<127) || byte=='\n' || byte=='\t') std::cerr << char(byte);
							else std::cerr << "\\x" << std::hex << unsigned(byte) << std::dec;
						}
						std::cerr << '\n';
					};
					// The guest heap component ships beside the runtime when the build provisioned it.
					if (entry->image.is_64 && !modules.all().contains("raven-rtl.dll")) {
						const auto component = std::filesystem::read_symlink("/proc/self/exe").parent_path() / "raven-rtl.dll";
						if (std::filesystem::exists(component))
							modules.add("raven-rtl.dll", read_module(component));
					}
					// The libraries the program and the DLLs shipped beside it import, at once or lazily, by lowercase file name. They are read
					// only as far as a question about them needs, as each is a file to open.
					std::set<std::string> imported_libraries;
					std::vector<std::string> pending;
					const auto lower = [](std::string name) {
						for (auto &character : name)
							if (character >= 'A' && character <= 'Z')
								character = static_cast<char>(character + ('a' - 'A'));
						if (name.find('.') == name.npos)
							name += ".dll";
						return name;
					};
					const auto visit = [&](const std::vector<raven::PEImport> &imports) {
						for (const auto &symbol : imports)
							if (imported_libraries.insert(lower(symbol.module)).second)
								pending.push_back(lower(symbol.module));
					};
					const auto visit_program = [&] {
						for (const auto &item : modules.all()) {
							visit(item.second->imports);
							for (const auto &descriptor : item.second->image.delay_imports())
								visit(descriptor.imports);
						}
						// A small launcher that loads its own libraries by name later, as an updater loads the one that does its work,
						// needs what they import as much as what it imports itself. A program that uses the window manager already gets
						// every component, so only one that does not looks at the libraries beside it; so does a .NET program, whose
						// assemblies fill its folder.
						const bool assembly = entry->image.directories[14].address && entry->image.directories[14].size;
						if (!imported_libraries.contains("user32.dll") && !assembly) {
							std::error_code error;
							size_t seen = 0;
							for (const auto &item : std::filesystem::directory_iterator(std::filesystem::absolute(argv[first_file]).parent_path(), error)) {
								if (++seen > 256)
									break;
								const auto file = lower(item.path().filename().string());
								if (!file.ends_with(".dll") || !item.is_regular_file(error) || item.file_size(error) > 32 * 1024 * 1024)
									continue;
								try {
									if (const auto bytes = source(file)) {
										const raven::PEImage image(*bytes);
										visit(image.imports());
										for (const auto &descriptor : image.delay_imports())
											visit(descriptor.imports);
									}
								} catch (const std::exception &) {
								}
							}
						}
					};
					const auto visit_next = [&] {
						const auto name = pending.back();
						pending.pop_back();
						// A file under an imported name that is not an image adds no names here; the loader reports it if the program loads it.
						try {
							if (const auto bytes = source(name)) {
								const raven::PEImage image(*bytes);
								visit(image.imports());
								// A library the program loads lazily still needs its components in place.
								for (const auto &descriptor : image.delay_imports())
									visit(descriptor.imports);
							}
						} catch (const std::runtime_error &) {
						}
					};
					// A .NET program reaches every system library through its runtime, which loads them as it needs them, and rundll32 and regsvr32 run a
					// library they know nothing about: they get every component.
					const bool managed = (entry->image.directories[14].address && entry->image.directories[14].size) ||
						std::filesystem::path(argv[first_file]).filename() == "rundll32.exe" || std::filesystem::path(argv[first_file]).filename() == "regsvr32.exe";
					const auto imports_any = [&](std::initializer_list<const char *> libraries) {
						const auto imported = [&](const char *library) {
							const std::string_view wanted(library);
							// A trailing '*' names a family of API set libraries.
							if (wanted.ends_with('*'))
								return std::any_of(imported_libraries.begin(), imported_libraries.end(), [&](const auto &name) { return name.starts_with(wanted.substr(0, wanted.size() - 1)); });
							return imported_libraries.contains(std::string(wanted));
						};
						while (!managed && std::none_of(libraries.begin(), libraries.end(), imported)) {
							if (pending.empty())
								return false;
							visit_next();
						}
						return true;
					};
					if (!managed)
						visit_program();
					if (imports_any({"opengl32.dll", "glu32.dll"})
#ifdef RAVEN_OPENGL
						&& !raven::OpenGLBridge::enabled()
#endif
						)
						if (const char *graphics = std::getenv("RAVEN_OPENGL_DIRECTORY"))
							for (const char *library : {"opengl32.dll", "glu32.dll"})
								if (!modules.all().contains(library)) {
									auto file = find_file(directory, library);
									if (!file)
										file = find_file(graphics, library);
									if (file)
										modules.add(library, read_module(*file));
								}
					// The common controls component stands in for comctl32.dll when the program does not ship its own.
					if (!modules.all().contains("comctl32.dll")) {
						const auto component = component_directory / "comctl32.dll";
						if (imports_any({"comctl32.dll", "user32.dll"}) && std::filesystem::exists(component))
							modules.add("comctl32.dll", read_module(component));
					}
					// Components that stand in for parts of system libraries are loaded beside the program that imports those libraries.
					const auto load_component = [&](const char *file, std::initializer_list<const char *> libraries) {
						if (modules.all().contains(file))
							return;
						const auto component = component_directory / file;
						if (imports_any(libraries) && std::filesystem::exists(component))
							modules.add(file, read_module(component));
					};
					// The user32 component supplies the built-in control classes and dialog manager to programs that use user32, and plays
					// metafiles for those that use GDI.
					load_component("raven-user32.dll", {"user32.dll", "gdi32.dll", "msimg32.dll"});
					// The shell component serves every graphical program, as libraries it loads later, such as a setup program's engine, import the
					// shell, the setup API and the dialogs that the program itself may not. A program that imports automation creates classes
					// through COM too, even when it loads ole32 only later; one that imports the Windows Runtime's activation and strings
					// (combase, runtimeobject, their API sets) activates its classes through the component.
					const auto shell_libraries = {"comdlg32.dll", "ole32.dll", "oleaut32.dll", "shell32.dll", "shlwapi.dll", "user32.dll",
						"combase.dll", "runtimeobject.dll", "api-ms-win-core-winrt-*"};
					load_component("raven-shell.dll", shell_libraries);
					// The setup API component: setup information files, file queues and cabinets, for the programs that import it and for
					// installers, whose engines and the advpack they load import it later.
					if (const auto setup = component_directory / "raven-setupapi.dll"; !modules.all().contains("raven-setupapi.dll") &&
						std::filesystem::exists(setup) && (raven::installer_like(entry->image, std::filesystem::path(argv[first_file]).filename().string()) ||
						imports_any({"setupapi.dll", "advpack.dll"})))
						modules.add("raven-setupapi.dll", read_module(setup));
					// Structured storage, the compound files installer packages are made of, and the memory streams of COM, which programs that
					// import automation use too. It goes with the shell component, which imports ole32 itself: ole32 is then in the process from
					// the start, and the libraries a program loads later, such as the Windows App SDK's XAML, find its streams there.
					load_component("raven-storage.dll", shell_libraries);
					// Automation (variants, safe arrays, BSTRs, type libraries) is the component's for every program: libraries loaded later, such
					// as the XML component, use it as much as the program does.
					if (const auto automation = component_directory / "oleaut32.dll"; !modules.all().contains("oleaut32.dll") && std::filesystem::exists(automation))
						modules.add("oleaut32.dll", read_module(automation));
					// The multimedia component answers for winmm.dll's callbacks and sound in every program, as libraries that play sound load
					// winmm.dll later as often as programs import it.
					if (const auto multimedia = component_directory / "raven-winmm.dll"; !modules.all().contains("raven-winmm.dll") &&
						std::filesystem::exists(multimedia))
						modules.add("raven-winmm.dll", read_module(multimedia));
					// The compression manager answers for msacm32.dll in every program, as libraries load it later as often as programs import it.
					if (const auto acm = component_directory / "raven-msacm32.dll"; !modules.all().contains("raven-msacm32.dll") &&
						std::filesystem::exists(acm))
						modules.add("raven-msacm32.dll", read_module(acm));
					// So do the cryptographic messages of crypt32.dll.
					if (const auto messages = component_directory / "raven-crypt32.dll"; !modules.all().contains("raven-crypt32.dll") &&
						std::filesystem::exists(messages))
						modules.add("raven-crypt32.dll", read_module(messages));
					// So does the part of the native API that stands on the Win32 one, which programs look up by name while they run.
					if (const auto native_api = component_directory / "raven-ntdll.dll"; !modules.all().contains("raven-ntdll.dll") &&
						std::filesystem::exists(native_api))
						modules.add("raven-ntdll.dll", read_module(native_api));
					if (entry->image.is_64)
						load_component("ucrtbase.dll", {"ucrtbase.dll", "api-ms-win-crt-*"});
					raven::DesktopPresentation presentation;
#ifdef RAVEN_WAYLAND
					raven::WaylandPresentation backend;
					if (wayland) presentation=backend.callbacks();
#else
					if (wayland) throw std::runtime_error("native Wayland presentation was not built");
#endif
#ifdef RAVEN_XCB
					raven::XcbPresentation x11_backend;
					if (x11) presentation=x11_backend.callbacks();
#else
					if (x11) throw std::runtime_error("native X11 presentation was not built");
#endif
					std::optional<raven::NativeLaunch> launch;
					{
						std::vector<std::string_view> arguments;
						for (int i=last_file+1;i<argc;++i) arguments.emplace_back(argv[i]);
						// The guest sees its own executable by a drive-qualified path, like any Windows process.
						const raven::NativePaths paths(prefix);
						// The trusted programs stand in the system directory, where the prefix keeps their copies.
						const auto runtime_file=std::filesystem::absolute(argv[first_file]);
						const auto image=raven::sandbox().trusted() ? (runtime_file.parent_path().filename()=="x86" ? u"C:\\Windows\\SysWOW64\\" :
							u"C:\\Windows\\System32\\")+raven::from_utf8(runtime_file.filename().string()) : paths.dos(runtime_file);
						launch=raven::NativeLaunch{image,raven::launch_command_line(image,arguments)};
						launch->suspended_fd = suspended_fd;
						launch->before_start = before_start;
						if (command_line_text) launch->command_line=raven::from_utf8(*command_line_text);
						if (directory_text) launch->directory=raven::from_utf8(*directory_text);
						if (app_user_model_id) launch->app_user_model_id=raven::from_utf8(*app_user_model_id);
						if (activation_uri) launch->activation_uri=raven::from_utf8(*activation_uri);
						if (handle_channel_fd>=0) raven::set_parent_channel(handle_channel_fd);
						// What the creator passes on arrives in anonymous files.
						const auto passed=[](int descriptor) {
							std::vector<uint8_t> bytes;
							uint8_t chunk[4096];
							for (ssize_t count;(count=::read(descriptor,chunk,sizeof(chunk)))!=0;) {
								if (count<0) { if (errno==EINTR) continue; break; }
								bytes.insert(bytes.end(),chunk,chunk+count);
							}
							::close(descriptor);
							return bytes;
						};
						// The handles arrive as descriptors, which their file describes.
						if (inherit_fd>=0) launch->inherited=raven::parse_inherited(passed(inherit_fd));
						if (startup_fd>=0) launch->startup=raven::parse_startup(passed(startup_fd));
						if (environment_fd>=0) {
							// The parent's environment block arrives in an anonymous file as UTF-16.
							std::string bytes;
							char chunk[4096];
							for (ssize_t count;(count=::read(environment_fd,chunk,sizeof(chunk)))!=0;) {
								if (count<0) { if (errno==EINTR) continue; break; }
								bytes.append(chunk,size_t(count));
							}
							::close(environment_fd);
							std::u16string block(bytes.size()/2,u'\0');
							std::memcpy(block.data(),bytes.data(),block.size()*2);
							launch->environment=std::move(block);
						}
						{
							std::vector<std::u16string> folders{launch->directory.empty() ? std::u16string(u"C:\\") : launch->directory};
							const char *guest_path = std::getenv("RAVEN_GUEST_PATH");
							const auto value = launch->environment ? raven::NativePaths::environment_value(*launch->environment, u"PATH") :
								guest_path ? std::optional<std::u16string>(raven::from_utf8(guest_path)) : std::nullopt;
							if (value)
								for (auto &folder : raven::NativePaths::path_folders(*value))
									folders.push_back(std::move(folder));
							for (const auto &folder : folders)
								if (const auto resolved = paths.resolve(folder); resolved && resolved->exists)
									later_folders.push_back(resolved->host);
						}
						// A console program started from a terminal has the terminal for its console, as Windows gives a console program the
						// console it was started from.
						if (!inherited_stdio && handle_channel_fd<0 && entry->image.subsystem==3 && (::isatty(0) || ::isatty(1)))
							inherited_stdio=true;
						if (inherited_stdio) launch->standard_fds={0,1,guest_error_fd};
					}
					raven::end_with_process();
					if (!entry->image.is_64)
						return last_result(raven::run_native_process_x86(modules, *entry, bootstrap.string(), timeout, launch, presentation, source),inherited_stdio);
					return last_result(raven::run_native_process(modules, *entry, bootstrap.string(), timeout, source, debug,presentation,launch),inherited_stdio);
				}
				return native_result(raven::run_native_modules(modules, *entry, bootstrap.string(), std::chrono::seconds(5)));
#else
				throw std::runtime_error("native execution requires an x86-64 Linux host");
#endif
			}
			const auto count = modules.bind_imports();
			std::cout << "Prepared " << modules.all().size() << " modules and bound " << count
				<< " imports (DLL initialization not implemented)\n";
			for (const auto &[name, module] : modules.all()) {
				for (const auto &symbol : module->imports) {
					uint64_t value = 0;
					for (size_t byte = 0; byte < (module->image.is_64 ? 8U : 4U); ++byte)
						value |= uint64_t(module->loaded.data()[symbol.iat_address + byte]) << (byte * 8);
					std::cout << name << ':' << symbol.module << '!'
						<< (symbol.by_ordinal ? "#" + std::to_string(symbol.ordinal) : symbol.name)
						<< " iat=0x" << std::hex << module->loaded.base() + symbol.iat_address
						<< " target=0x" << value << std::dec << '\n';
				}
			}
			return 0;
		}
		const auto bytes = read_file(argv[run_entry ? 3 : 2]);
		const raven::PEImage image(bytes);
		const auto imports = image.imports();
		if (run_entry) {
#ifdef RAVEN_NATIVE_CPU
			raven::LoadedImage loaded(image, image.image_base);
			const auto bootstrap = std::filesystem::read_symlink("/proc/self/exe").parent_path() / "raven-bootstrap";
			return native_result(raven::run_native_entry(image, loaded, bootstrap.string(), std::chrono::seconds(5)));
#else
			throw std::runtime_error("native execution requires an x86-64 Linux host");
#endif
		}
		if (!dump_image)
			std::cout << (image.is_64 ? "PE64" : "PE32") << " base=0x" << std::hex << image.image_base
				<< " entry=0x" << image.entry << " size=0x" << image.image_size
				<< std::dec << " sections=" << image.sections.size() << " imports=" << imports.size() << '\n';
		if (mode == "--inspect-resources") {
			const auto key = [](const raven::ResourceKey &value) {
				if (const auto *id = std::get_if<uint32_t>(&value)) {
					std::cout << '#' << *id;
					return;
				}
				std::cout << '"';
				for (const auto character : std::get<std::u16string>(value)) {
					if (character >= 32 && character <= 126 && character != '"' && character != '\\')
						std::cout << static_cast<char>(character);
					else
						std::cout << "\\u" << std::hex << std::setw(4) << std::setfill('0')
							<< uint32_t(character) << std::dec << std::setfill(' ');
				}
				std::cout << '"';
			};
			for (const auto &resource : image.resources()) {
				std::cout << "Resource type=";
				key(resource.type);
				std::cout << " name=";
				key(resource.name);
				std::cout << " language=" << resource.language << " info=0x" << std::hex << resource.entry_address
					<< " data=0x" << resource.data_address << std::dec << " size=" << resource.size
					<< " codepage=" << resource.code_page << '\n';
			}
			return 0;
		}
		if (mode == "--inspect-delay-imports") {
			for (const auto &descriptor : image.delay_imports()) {
				std::cout << "Delay module=" << std::quoted(descriptor.module) << " descriptor=0x" << std::hex
					<< descriptor.descriptor_address << " handle=0x" << descriptor.module_handle_address
					<< " iat=0x" << descriptor.iat_address << " lookup=0x" << descriptor.lookup_address
					<< " bound=0x" << descriptor.bound_address << " unload=0x" << descriptor.unload_address
					<< " timestamp=0x" << descriptor.timestamp << std::dec << '\n';
				for (const auto &symbol : descriptor.imports)
					std::cout << descriptor.module << '!' << (symbol.by_ordinal ? "#" +
						std::to_string(symbol.ordinal) : symbol.name) << " iat=0x" << std::hex
						<< symbol.iat_address << std::dec << '\n';
			}
			return 0;
		}
		if (mode == "--inspect-exports") {
			for (const auto &symbol : image.exports()) {
				std::cout << symbol.ordinal << " 0x" << std::hex << symbol.address << std::dec
					<< ' ' << std::quoted(symbol.forwarder);
				for (const auto &name : symbol.names)
					std::cout << ' ' << std::quoted(name);
				std::cout << '\n';
			}
			return 0;
		}
		if (map_image) {
			uint64_t base = image.image_base;
			if (argc == 4) {
				size_t consumed = 0;
				base = std::stoull(argv[3], &consumed, 0);
				if (consumed != std::string(argv[3]).size())
					throw std::runtime_error("invalid image base argument");
			}
			raven::LoadedImage loaded(image, base);
			if (dump_image) {
				std::cout.write(reinterpret_cast<const char *>(loaded.data().data()),
					static_cast<std::streamsize>(loaded.data().size()));
				if (!std::cout)
					throw std::runtime_error("cannot write loaded image");
				return 0;
			}
			std::cout << "Shared image base=0x" << std::hex << loaded.base() << std::dec
				<< " bytes=" << loaded.data().size() << " relocations=" << loaded.relocation_count() << '\n';
			for (const auto &mapping : loaded.mappings())
				std::cout << "Mapping address=0x" << std::hex << mapping.address << " size=0x" << mapping.size
					<< " offset=0x" << mapping.file_offset << std::dec << " protection=" << mapping.protection << '\n';
			return 0;
		}
		std::map<std::string, size_t> modules;
		for (const auto &import : imports)
			++modules[import.module];
		if (std::string(argv[1]) == "--inspect-imports") {
			for (const auto &import : imports)
				std::cout << import.module << '!' << (import.by_ordinal ? "#" + std::to_string(import.ordinal) : import.name) << '\n';
		} else {
			for (const auto &[module, count] : modules)
				std::cout << module << ' ' << count << '\n';
		}
		return 0;
	} catch (const std::exception &error) {
		std::cerr << "raven: " << error.what() << '\n';
		return 1;
	}
}
