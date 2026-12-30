#pragma once

#include "api.h"
#include "access_token.h"
#include "guest_allocator.h"
#include "locales.h"
#include "memory.h"
#include "objects.h"
#include "paths.h"
#include "completion_port.h"
#include "mailslot.h"
#include "pipe.h"
#include "session.h"
#include "desktop/system_parameters.h"
#include "graphics/icon_bitmap.h"
#include "threads.h"
#include "unload_trace.h"
#include <array>
#include <optional>
#include <span>
#include <string>
#include "pe/module_set.h"

namespace raven {

// Thrown by a host handler that moved the guest to another place; the call loop at the named nesting level resumes it.
struct ExecutionRedirected {
	size_t level;
};

// Raised to end the process from deep inside a handler; the call loop turns it into the process result.
struct ProcessExit {
	uint32_t code;
	uint64_t instruction;
	// Terminated rather than exited: no DLL or TLS detach notification runs, as with TerminateProcess and fatal faults on Windows.
	bool terminated = false;
};

// Process-wide services that the native kernel32 handlers share; every member outlives the handlers.
struct KernelContext {
	NativeProcess &process;
	NativeEnvironment &environment;
	NativeMemory &memory;
	GuestAllocator &allocator;
	NativeObjects &objects;
	NativeThreads &threads;
	NativePaths &paths;
	ModuleSet &modules;
	const PEModule &entry;
	const NativeLaunch &launch;
	// Runs a guest function to completion (callbacks, thread start routines); stops propagate as exceptions.
	std::function<NativeResult(uint64_t, std::span<const uint64_t>)> call;
	// Top-level exception filter installed by the program (SetUnhandledExceptionFilter).
	uint64_t unhandled_filter = 0;
	bool shutdown_in_progress = false;
	// Threads another process started here (CreateRemoteThread) before the main thread initialized the process, as into a program started
	// suspended: on Windows the first thread to run initialises the process, so they wait until it is and then run.
	std::vector<uint32_t> early_threads;
	bool initialized = false;
	// Wakes the threads that wait on an address (WakeByAddressSingle with all false, WakeByAddressAll with it true) from a host thread
	// that does not hold the turn, and tells whether one woke; the waiters are looked at again (set by the synchronization handlers).
	std::function<bool(uint64_t, bool)> wake_address_beside;
	// RtlWaitOnAddress from a host thread that does not hold the turn: the address, the bytes it is compared with and the NT time-out
	// (none for ever). True when the value differs or a wake came, false on the time-out, nothing when the wait has to go the usual way.
	std::function<std::optional<bool>(uint64_t, std::span<const uint8_t>, std::optional<int64_t>)> wait_address_beside;
	// Delivers a CPU fault to the guest's handlers; never returns normally (it redirects or ends the process).
	std::function<void(const NativeResult &)> raise_fault;
	// At an API call made inside callbacks: ends those the guest has left without returning, and makes the call again at the nesting
	// its stack belongs to (it then never returns).
	std::function<void()> leave_abandoned_callbacks;
	// Walks the guest stack with the unwind tables and names each caller as module+offset (diagnostics only).
	std::function<std::string()> describe_stack;
	// The return addresses of the guest's callers, innermost first, from the code that called the API, at most the count asked for.
	// Unset in a process whose stacks are not walked: no frames.
	std::function<std::vector<uint64_t>(size_t)> capture_stack;
	// The module and offset of a guest address, as describe_stack names a frame; the address alone outside every module.
	std::function<std::string(uint64_t)> describe_address;
	// The Windows path of the file a view of this process shows at an address; empty where there is no such view.
	std::function<std::u16string(uint64_t)> viewed_file;
	// Current and new queue categories for a thread; the last argument clears the requested new bits.
	std::function<uint32_t(uint32_t,uint32_t,bool)> queue_status;
	// After a poll of a thread's queue found nothing: lets the guest answer the next polls itself for a moment.
	std::function<void(uint32_t)> queue_quiet;
	// Shows waiting frames on the calling thread. Returns when to look again.
	std::function<std::chrono::steady_clock::time_point()> present_frames;
	// Takes a reference on the loaded module at this base, or pins it for the life of the process (GetModuleHandleEx).
	std::function<void(uint64_t, bool)> reference_module;
	// The loaded module a guest string names, by name or by path, as GetModuleHandle finds it (zero, with the last error set, if none).
	std::function<uint64_t(uint64_t, bool)> module_named;
	// Posts a message to a window's queue as PostMessage does, from the scheduler's own work as well as from a call; false when there is
	// no such window (set by the window manager).
	std::function<bool(uint64_t, uint32_t, uint64_t, uint64_t)> post_window_message;
	// The picture of an icon, no larger than this many pixels a side (set by the window manager), and the icons near the clock.
	std::function<std::optional<IconBitmap>(uint64_t, uint32_t)> icon_picture;
	std::shared_ptr<class TrayIcons> tray;
	// The environment variables the program has now, as the block a new process receives (set by the system handlers).
	std::function<std::u16string()> environment_block;
	// A certificate context for the first of these encoded certificates, its store a new memory store holding them all, as Schannel
	// returns the chain a TLS peer sent; zero when it cannot be made (set by the crypt32 handlers).
	std::function<uint64_t(ApiCall &, const std::vector<std::vector<uint8_t>> &)> certificate_with_store;
	// The user's own formats, and what happens when the program changes them (see locale_api.cpp).
	std::shared_ptr<LocaleSettings> locale_settings;
	std::function<void()> locale_changed;
	// Started operations that finish later, such as overlapped socket transfers.
	std::shared_ptr<Reactor> reactor = std::make_shared<Reactor>();
	// Named pipes served by this process and the pipe operations that have not finished.
	std::shared_ptr<PipeState> pipes = std::make_shared<PipeState>();
	// The mailslots this process reads, and the reads that wait for a message.
	std::shared_ptr<MailslotState> mailslots = std::make_shared<MailslotState>();
	std::shared_ptr<AccessToken> process_token = std::make_shared<AccessToken>();
	// The libraries the process unloaded last (RtlGetUnloadEventTraceEx).
	std::shared_ptr<UnloadTrace> unloads = std::make_shared<UnloadTrace>();
};

// Windows FILETIME ticks are 100 ns units since 1601-01-01.
inline constexpr uint64_t filetime_epoch_offset = 11644473600ULL * 10000000ULL;
// The performance counter in 100 ns units: the host's monotonic clock, as QueryPerformanceCounter reports it.
uint64_t counter_ticks();
// GetTickCount64: the tick count of the shared user data page, in milliseconds (see environment.cpp).
uint64_t shared_tick_count();
// The counter span of the current local second and its SYSTEMTIME, as the guest's GetLocalTime reads them.
std::array<uint64_t, 4> local_second();

void register_exception_api(ApiRegistry &registry, KernelContext &context, class NativeUnwinder &unwinder);
class NativeRegistry;
void register_registry_api(ApiRegistry &registry, KernelContext &context, NativeRegistry &hive);
void register_registry_tree_api(ApiRegistry &registry, KernelContext &context, NativeRegistry &hive);
void register_policy_api(ApiRegistry &registry, KernelContext &context, NativeRegistry &hive);
void register_safer_api(ApiRegistry &registry, KernelContext &context);
void register_object_security_api(ApiRegistry &registry, KernelContext &context);
void register_performance_api(ApiRegistry &registry, KernelContext &context);
void register_performance_provider_api(ApiRegistry &registry, KernelContext &context);
void register_color_profile_api(ApiRegistry &registry, KernelContext &context);
void register_web_folder_api(ApiRegistry &registry);
void register_dns_api(ApiRegistry &registry, KernelContext &context);
void register_network_accounts_api(ApiRegistry &registry, KernelContext &context);
void register_directory_service_api(ApiRegistry &registry, KernelContext &context);
void register_logon_api(ApiRegistry &registry, KernelContext &context);
void register_absent_services_api(ApiRegistry &registry);
void register_device_tree_api(ApiRegistry &registry, NativeRegistry &hive);
void register_computer_settings_api(ApiRegistry &registry, KernelContext &context);
void register_shlwapi_settings_api(ApiRegistry &registry);
void register_shlwapi_path_api(ApiRegistry &registry, KernelContext &context);
void apply_registry_settings(NativeRegistry &hive);
// The user's Control Panel key, for the settings the desktop answers for.
ControlPanel control_panel_of(NativeRegistry &hive);
void register_httpapi(ApiRegistry &registry, KernelContext &context, NativeRegistry &hive);
void register_service_api(ApiRegistry &registry, KernelContext &context, NativeRegistry &hive);
void register_platform_api(ApiRegistry &registry, KernelContext &context, NativeRegistry &hive);
void register_shell_api(ApiRegistry &registry, KernelContext &context, NativeRegistry &hive);
// Shell_NotifyIcon, and the name the desktop shows the program under.
void register_tray_api(ApiRegistry &registry, KernelContext &context);
std::string program_name(const KernelContext &context);
void register_version_api(ApiRegistry &registry, KernelContext &context);
void register_shlwapi_api(ApiRegistry &registry, KernelContext &context);
void register_file_api(ApiRegistry &registry, KernelContext &context);
void register_system_api(ApiRegistry &registry, KernelContext &context);
void register_sync_api(ApiRegistry &registry, KernelContext &context);
void register_thread_api(ApiRegistry &registry, KernelContext &context);
void register_memory_api(ApiRegistry &registry, KernelContext &context);
// The blocks of LocalAlloc and GlobalAlloc.
void register_block_api(ApiRegistry &registry, GuestAllocator &allocator);
void register_text_api(ApiRegistry &registry, KernelContext &context);
// The locales, dates and times, the languages of the interface and the regions.
void register_locale_api(ApiRegistry &registry, KernelContext &context);
// Numbers, amounts of money and the lists of the locale's calendars, formats and languages.
void register_locale_format_api(ApiRegistry &registry, KernelContext &context);
// EnumResourceTypes, EnumResourceNames and EnumResourceLanguages.
void register_resource_list_api(ApiRegistry &registry, KernelContext &context);
// The calls of kernel32 that stand on other calls or name things this system does not have.
void register_kernel_calls_api(ApiRegistry &registry, KernelContext &context);
void register_rare_kernel_api(ApiRegistry &registry, KernelContext &context);
void register_web_names_api(ApiRegistry &registry, KernelContext &context);
// The console functions over the host terminal.
void register_console_api(ApiRegistry &registry, KernelContext &context);
// ReadFile on the console's input: a line, or typed characters, as ReadConsoleA reads them. False for any other handle.
bool read_console_file(KernelContext &context, ApiCall &call);
// CreateFile of CONIN$, CONOUT$ or CON: the host terminal. False when the name is another device or no terminal is there.
bool open_console_device(KernelContext &context, ApiCall &call, std::u16string_view name, uint32_t access, bool inheritable);
void register_process_api(ApiRegistry &registry, KernelContext &context);
void register_security_api(ApiRegistry &registry, KernelContext &context);
// The Schannel TLS client of SSPI over the host's OpenSSL.
void register_schannel_api(ApiRegistry &registry, KernelContext &context);
void register_child_process_api(ApiRegistry &registry, KernelContext &context);
void register_winsock_api(ApiRegistry &registry, KernelContext &context);
void register_winsock_lookup_api(ApiRegistry &registry, KernelContext &context);
void register_winsock_catalog_api(ApiRegistry &registry);
void register_alpc_api(ApiRegistry &registry, KernelContext &context);
// The display driver thunks of gdi32: GPU resources shared between devices by global and NT handles (d3dkmt_api.cpp).
void register_d3dkmt_api(ApiRegistry &registry, KernelContext &context);
// WinINet's synchronous HTTP client over host sockets and the host's OpenSSL.
void register_wininet_api(ApiRegistry &registry, KernelContext &context);
void register_opencl_api(ApiRegistry &registry, KernelContext &context);
// SetFileCompletionNotificationModes for a socket handle or an AFD endpoint; false when the handle is neither.
bool set_socket_completion_modes(NativeObjects &objects, uint64_t handle, uint32_t modes);
// AFD, the socket driver's device (winsock_api.cpp): an endpoint opened as \Device\Afd\<name>, which reports socket readiness
// through IOCTL_AFD_POLL.
std::shared_ptr<KernelObject> make_afd_endpoint();
// NtDeviceIoControlFile on an AFD endpoint; false when the handle is not one.
bool afd_device_control(KernelContext &context, ApiCall &call);
// Cancels an endpoint's polls, every one or the one with this IO_STATUS_BLOCK: nothing when the handle is not an endpoint, else
// whether a poll was found.
std::optional<bool> afd_cancel(KernelContext &context, uint64_t handle, uint64_t status_block);
void register_host_api(ApiRegistry &registry, KernelContext &context);
void register_network_api(ApiRegistry &registry, KernelContext &context);
void register_endpoint_api(ApiRegistry &registry, KernelContext &context);
void register_route_api(ApiRegistry &registry, KernelContext &context);
// The credentials programs keep for the user (CredWrite and its family).
void register_credential_api(ApiRegistry &registry, KernelContext &context);
// XInput and the host's game controllers.
void register_gamepad_api(ApiRegistry &registry);
void register_job_api(ApiRegistry &registry, KernelContext &context);
// winmm wave output through the host sound server.
void register_wave_api(ApiRegistry &registry, KernelContext &context);
// MIDI and auxiliary devices as on a machine with none, for programs of either width.
void register_midi_api(ApiRegistry &registry);
void register_mmio_api(ApiRegistry &registry, KernelContext &context);
// user32's DDE Management Library: instances, string handles and service names.
void register_process_info_api(ApiRegistry &registry, KernelContext &context);
void register_crypt32_api(ApiRegistry &registry, KernelContext &context, NativeRegistry &hive);
void register_bcrypt_api(ApiRegistry &registry, KernelContext &context);
void register_font_service(ApiRegistry &registry, KernelContext &context);
void register_sandbox_api(ApiRegistry &registry, KernelContext &context);
// The HLSL compiler behind d3dcompiler_47.dll: requests from the guest component, results read back in parts.
void register_shader_service(ApiRegistry &registry, KernelContext &context);
// The sound engine for the guest's audio components: streams whose samples and counters live in a page the guest maps (raven_audio.h).
void register_audio_service(ApiRegistry &registry, KernelContext &context);
// The waits and wakes on the words of the memory the program that started the runtime shares with the Windows program (link.h).
void register_link_service(ApiRegistry &registry, KernelContext &context);
void register_wma_service(ApiRegistry &registry);
// Media files split and decoded by GStreamer for the guest's Media Foundation (raven_media.h).
void register_media_service(ApiRegistry &registry, KernelContext &context);
void register_media_maker_service(ApiRegistry &registry, KernelContext &context);
// An installed font family as GDI enumerates it: the face closest to regular, and the scripts and code pages its OS/2 table claims.
struct InstalledFamily {
	std::u16string name;
	uint32_t weight = 400;
	bool italic = false;
	bool fixed = false;
	uint32_t unicode_ranges[4]{};
	uint32_t code_pages[2]{};
};
// The families of the fonts installed in the prefix, in name order; none without FreeType.
std::vector<InstalledFamily> installed_font_families();
// The faces of one of those families, each weight and slant once.
std::vector<InstalledFamily> installed_font_faces(std::u16string_view name);
// The family text of that name is drawn with, one a program added and keeps out of the lists too.
std::optional<InstalledFamily> find_font_family(std::u16string_view name);
void register_canvas_service(ApiRegistry &registry, KernelContext &context);
// Starts the program an application name or command line names, looked up the way Windows does; null with the Windows error otherwise.
std::shared_ptr<class ProcessObject> start_program(KernelContext &context, const std::u16string &application, const std::u16string &line,
	const std::u16string &directory, const int (&standard)[3], const std::u16string &environment, int *gate, uint32_t &error,
	std::vector<InheritedHandle> inherited = {}, std::u16string_view app_user_model_id = {}, std::u16string_view activation_uri = {},
	const NativeStartup &startup = {});
// Puts a child process into a job; false with the Windows error otherwise.
bool assign_to_job(KernelContext &context, uint64_t job, const std::shared_ptr<class ProcessObject> &process, uint32_t &error);
// Runs the user APCs queued to the current thread, oldest first, as an alertable wait does before it ends with WAIT_IO_COMPLETION; true
// when any ran. A stop inside one propagates as the NativeResult.
bool run_user_apcs(KernelContext &context);

}
