#pragma once

#include "cpu/native_cpu.h"
#include "inherit.h"

#include <string_view>
#include <string>
#include <functional>
#include <optional>
#include <array>
#include <map>
#include <mutex>
#include <atomic>

namespace raven {

// The end of the user address range of a 64-bit Windows process. The host's own mappings in the guest sit near its top; a request
// that meets one of them fails as any taken range does.
inline constexpr uint64_t native_user_limit = 0x7fffffff0000ULL;

struct NativeStartup {
	std::optional<std::u16string> title;
	std::array<uint32_t,7> geometry{};
	uint32_t flags = 0;
	uint16_t show_window = 1;
	std::vector<uint8_t> runtime_data;
	// The terminal that is the console of the program, a descriptor of the runtime that starts it; -1 for that runtime's own. It is
	// handed over on its own, not with the rest.
	int terminal = -1;
};

// What a program tells the one it starts about how to begin, without the title, as bytes for the runtime that runs it.
std::vector<uint8_t> serialize_startup(const NativeStartup &startup);
// The default for bytes that are not such a description.
NativeStartup parse_startup(std::span<const uint8_t> bytes);

struct NativeLaunch {
	std::u16string image_path;
	std::u16string command_line;
	NativeStartup startup{};
	std::array<int,3> standard_fds{-1,-1,-1};
	// The current directory the program starts in; empty for the default.
	std::u16string directory;
	// The environment the program starts with, as "NAME=VALUE" entries each ended by a zero; absent for the default one.
	std::optional<std::u16string> environment;
	// The handles the program received from the process that created it.
	std::vector<InheritedHandle> inherited;
	// The primary thread stays suspended after its process environment and request channel exist.
	int suspended_fd = -1;
	std::u16string app_user_model_id;
	// The address an app of a package was started with through its protocol.
	std::u16string activation_uri;
	// What the program waits for once its process is made and before anything of it runs, if anything.
	std::function<void()> before_start;
};

// Initial x64 thread fields only. Mappings belong to the process and survive this view.
class NativeEnvironment {
public:
	NativeEnvironment(NativeProcess &process, uint64_t image_base, uint32_t process_id, uint32_t thread_id);
	// The block of the guest thread the calling host thread works for (see set_current).
	uint64_t teb() const { return block(); }
	uint64_t peb() const { return process_block; }
	// Guest address of the ANSI command line, valid once process parameters exist.
	uint64_t command_line() const { return command_line_ansi; }
	uint32_t last_error() const;
	void set_last_error(uint32_t error);
	// The locale of the current guest thread, which its block holds.
	uint32_t thread_locale() const;
	void set_thread_locale(uint32_t locale);
	uint64_t prepare_heaps();
	void publish_process_heap(uint64_t heap);
	// The heap the PEB names: the one published above, or the handle every 32-bit program has.
	uint64_t process_heap() const;
	static constexpr uint32_t x86_process_heap = 0x00150000;
	// The show command SW_SHOWDEFAULT stands for: the one the creator of the process asked for, or SW_SHOWNORMAL.
	uint32_t show_default() const { return default_show; }
	void prepare_parameters(const NativeLaunch &launch,
		std::array<uint64_t,3> standard_handles={UINT64_MAX,UINT64_MAX,UINT64_MAX});
	// Per-thread TEB for guest threads beyond the first (x64). The block is not current until set_current names it.
	uint64_t create_thread_block(uint64_t stack_base, uint64_t stack_limit, uint32_t thread_id);
	void release_thread_block(uint64_t teb);
	// Names the guest thread the calling host thread works for from now on: each host thread has its own, so a host thread that takes
	// the turn changes no other's. A host thread that named none works for the first thread.
	void set_current(uint64_t teb) { current = {id, teb}; }
	// The block of the guest thread the calling host thread serves, which it answers for beside the turn as well; 0 for a host thread
	// that serves no guest thread of its own.
	static void set_own(uint64_t teb) { own_block = teb; }
	// The last error of the calling host thread's own guest thread, read and written straight in its block, without the turn; nothing
	// when the host thread serves no guest thread or the block cannot be reached.
	std::optional<uint32_t> own_last_error() const;
	bool set_own_last_error(uint32_t error);
	// The id of the guest thread whose block is current.
	uint32_t thread_id() const
	{
		std::lock_guard lock(thread_ids_lock);
		const auto found = thread_ids.find(block());
		return found == thread_ids.end() ? 0 : found->second;
	}
	static constexpr uint32_t heap_capacity = 512;
	bool dispatch(std::string_view name);
	// SetStdHandle: the handle the process parameters hold for STD_INPUT_HANDLE, STD_OUTPUT_HANDLE or STD_ERROR_HANDLE, which
	// GetStdHandle and the programs started later read; false for another selector.
	bool set_standard_handle(uint32_t selector, uint64_t handle);
	static std::span<const std::string_view> nt_exports();

private:
	NativeProcess &process;
	// The first thread's block, which a host thread that named no other works for.
	uint64_t thread_block = 0;
	struct Current {
		uint64_t environment;
		uint64_t block;
	};
	static inline thread_local Current current{};
	static inline std::atomic<uint64_t> ids{0};
	const uint64_t id = ++ids;
	uint64_t block() const { return current.environment == id ? current.block : thread_block; }
	static inline thread_local uint64_t own_block = 0;
	size_t last_error_offset() const;
	size_t locale_offset() const;
	uint64_t process_block = 0;
	uint64_t heap_storage = 0;
	uint64_t command_line_ansi = 0;
	uint64_t startup_info_ansi = 0;
	uint32_t default_show = 1;
	// The thread id of every block, which host threads read beside the turn as well.
	mutable std::mutex thread_ids_lock;
	std::map<uint64_t, uint32_t> thread_ids;
	void require_current() const;
	void x86_constructor(uint64_t image_base, uint32_t process_id, uint32_t thread_id);
	void prepare_parameters_x86(const NativeLaunch &launch, std::array<uint64_t,3> standard_handles);
	uint64_t pointer(uint64_t address) const;
	bool system_information();
	bool startup_information(std::string_view name);
	bool multibyte_information(std::string_view name);
};

}
