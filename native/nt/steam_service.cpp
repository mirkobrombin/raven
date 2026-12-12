#include "confine.h"
#include "kernel_context.h"
#include "paths.h"
#include "prefix.h"
#include "registry.h"
#include "text.h"
#include "warm_host.h"

#include <algorithm>
#include <bit>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <string>
#include <strings.h>
#include <sys/stat.h>
#include <type_traits>
#include <unistd.h>
#include <vector>

namespace raven {

namespace {

// The bridge from the guest's steamclient64.dll to the Linux Steam client, as Proton's lsteamclient does it: steamclient.so runs in
// the runtime, and each method of an interface object it hands out is called with the guest's arguments copied in and its buffers copied
// back. The guest only ever names objects this side handed out and has not released, so it cannot make the runtime call an address of
// its choice.

struct SteamInterface {
	const char *version;
	uint32_t first, count;
};

// A callback whose 64-bit layout differs: Linux packs callbacks to four bytes, Windows to eight.
struct SteamCallbackLayout {
	int id, windows_size, linux_size;
	void (*convert)(void *to, const void *from);
};

// CallbackMsg_t, the same on both sides in 64 bits.
struct CallbackMessage {
	int32_t user, id;
	uint8_t *data;
	int32_t size;
};

constexpr size_t largest_buffer = 64u << 20;

struct SteamLibrary {
	void *(*create)(const char *, int *) = nullptr;
	bool (*get_callback)(int32_t, CallbackMessage *, int32_t *) = nullptr;
	bool (*free_callback)(int32_t) = nullptr;
	bool (*call_result)(int32_t, uint64_t, void *, int, int, bool *) = nullptr;
	void (*release_memory)(int) = nullptr;
	bool (*known)(const char *) = nullptr;
	void (*missing)(int32_t, const char *) = nullptr;
};

// Steam's client for 64-bit programs, where Steam keeps it for every Linux game; null when Steam is not installed. It reads the app id
// from this process's environment as it loads, so the program's SteamAppId is put there first, once; one the runtime has already stays.
// The runtime's threads run by then: setenv is safe beside their getenv only because glibc 2.41 and later never free an old environ
// (glibc commit 7a61e7f557a9, "stdlib: Make getenv thread-safe in more cases").
const SteamLibrary *steam_library(const KernelContext &context)
{
	static const SteamLibrary *loaded = [&] () -> const SteamLibrary * {
		const auto block = context.environment_block ? context.environment_block() : std::u16string();
		for (size_t at = 0, end; (end = block.find(u'\0', at)) != block.npos && end > at; at = end + 1) {
			const auto entry = to_utf8(block.substr(at, end - at));
			if (entry.size() > 11 && !::strncasecmp(entry.c_str(), "SteamAppId=", 11))
				::setenv("SteamAppId", entry.c_str() + 11, 0);
		}
		const char *home = std::getenv("HOME");
		const auto path = std::string(home ? home : "") + "/.steam/sdk64/steamclient.so";
		void *library = ::dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
		if (!library) {
			std::fprintf(stderr, "raven: steamclient64.dll: no Steam client: %s\n", ::dlerror());
			return nullptr;
		}
		static SteamLibrary steam;
		const auto bind = [&](auto &function, const char *name) { function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(::dlsym(library, name)); };
		bind(steam.create, "CreateInterface");
		bind(steam.get_callback, "Steam_BGetCallback");
		bind(steam.free_callback, "Steam_FreeLastCallback");
		bind(steam.call_result, "Steam_GetAPICallResult");
		bind(steam.release_memory, "Steam_ReleaseThreadLocalMemory");
		bind(steam.known, "Steam_IsKnownInterface");
		bind(steam.missing, "Steam_NotifyMissingInterface");
		return steam.create && steam.get_callback && steam.free_callback && steam.call_result ? &steam : nullptr;
	}();
	return loaded;
}

// An object handed to the guest: its interface, and the pipe and user it came from (-1 for an object of the whole client).
struct SteamObject {
	uint32_t interface_index;
	int32_t pipe, user;
};

std::mutex steam_mutex;
std::map<uint64_t, SteamObject> steam_objects;
// The last callback of each pipe in the guest's layout, until the guest frees it.
std::map<int32_t, std::vector<uint8_t>> steam_callbacks;

// A guest buffer's host copy, as whatever pointer the method takes.
struct HostPointer {
	void *pointer;
	template<typename T> operator T *() const { return static_cast<T *>(pointer); }
	explicit operator bool() const { return pointer; }
};

// A guest buffer: copied in before the call (the bytes Steam leaves alone stay as they were) and back after it.
class GuestBytes {
public:
	GuestBytes(ApiCall &api, uint64_t address, size_t size, size_t room) : api(api), address(address), size(size), bytes(std::max<size_t>(room, 1))
	{
		if (address && size)
			std::memcpy(bytes.data(), api.read(address, size).data(), size);
	}
	HostPointer data() { return {address ? bytes.data() : nullptr}; }
	// The text Steam left in the buffer, up to its terminator or the buffer's end.
	std::string text() const { return std::string(reinterpret_cast<const char *>(bytes.data()), strnlen(reinterpret_cast<const char *>(bytes.data()), size)); }
	// Puts a terminated text in its place, cut to the buffer: the bytes written with the terminator.
	size_t set_text(const std::string &text)
	{
		if (!size)
			return 0;
		const size_t length = std::min(text.size(), size - 1);
		std::memcpy(bytes.data(), text.data(), length);
		bytes[length] = 0;
		return length + 1;
	}
	void put() const
	{
		if (address && size)
			api.write(address, std::span(bytes.data(), size));
	}

private:
	ApiCall &api;
	uint64_t address;
	size_t size;
	std::vector<uint8_t> bytes;
};

struct GuestText {
	std::string text;
	bool present;
	const char *get() const { return present ? text.c_str() : nullptr; }
};

const SteamCallbackLayout *callback_layout(int id, int size, bool windows);

// One method call: the object, the guest's argument words and the guest memory behind them.
class SteamCall {
public:
	SteamCall(ApiCall &api, const NativePaths &paths, void *object, std::vector<uint64_t> words) : api(api), paths(paths), self(object), words(std::move(words)) {}
	uint64_t word(size_t index) const { return index < words.size() ? words[index] : 0; }
	// A size or count the guest passes: one Steam can be given as it is, since the host buffer holds that much.
	size_t count(size_t index) const
	{
		const auto value = uint32_t(word(index));
		if (value > largest_buffer)
			throw ApiFault{};
		return value;
	}
	template<typename R, typename... A> R call(size_t slot, A... arguments)
	{
		return (*reinterpret_cast<R (***)(void *, A...)>(self))[slot](self, arguments...);
	}
	// ConnectToGlobalUser points the drivers at Steam's cache. A child inherits its parent's confinement.
	int32_t connect_user(size_t slot)
	{
		std::vector<std::pair<const char *, std::string>> caches;
		if (confined() || host_brokered())
			for (const char *key : {"__GL_SHADER_DISK_CACHE_PATH", "MESA_SHADER_CACHE_DIR"})
				if (const char *path = std::getenv(key))
					caches.emplace_back(key, path);
		const auto user = call<int32_t, int32_t>(slot, int32_t(word(0)));
		// Adding an entry can move the environment while another thread reads it on older glibc.
		for (const auto &[key, path] : caches) {
			const char *current = std::getenv(key);
			if (current && path != current && ::setenv(key, path.c_str(), 1))
				std::fprintf(stderr, "raven: cannot restore %s: %s\n", key, std::strerror(errno));
		}
		return user;
	}
	GuestText text(uint64_t address) const { return {address ? api.narrow(address) : std::string(), address != 0}; }
	// A DOS path of the program as the host's path Steam reads. Steam reads outside the confinement, so it gets only a path the runtime
	// itself can open for reading, as the runtime opens a file (the broker for a grant made later); any other reaches it empty. A link of
	// the prefix is checked where it leads.
	GuestText host_path(uint64_t address) const
	{
		auto text = this->text(address);
		const auto found = address ? paths.resolve(from_utf8(text.text)) : std::nullopt;
		text.text = found && !found->denied && readable(found->host) ? found->host.string() : std::string();
		return text;
	}
	static bool readable(const std::filesystem::path &host)
	{
		int descriptor = ::open(host.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
		if (descriptor < 0 && errno == EACCES && confined())
			descriptor = brokered_open(host, O_RDONLY | O_NONBLOCK, 0);
		if (descriptor >= 0)
			::close(descriptor);
		return descriptor >= 0;
	}
	// A host path Steam gives as the program's DOS path.
	std::string dos_path(const char *host) const { return host && *host ? to_utf8(paths.dos(host)) : std::string(); }
	// A buffer Steam filled with a host path, put back as a DOS path: the bytes copied with the terminator.
	uint64_t put_path(GuestBytes &bytes) const
	{
		const auto text = bytes.text();
		const auto copied = bytes.set_text(text.empty() ? text : dos_path(text.c_str()));
		bytes.put();
		return copied;
	}
	GuestBytes bytes(uint64_t address, size_t size, size_t room = 1) const
	{
		if (size > largest_buffer / room)
			throw ApiFault{};
		return GuestBytes(api, address, size, size * room);
	}
	template<typename T> void put(uint64_t address, const T &value) const
	{
		if (address)
			api.write(address, std::span(reinterpret_cast<const uint8_t *>(&value), sizeof value));
	}
	uint64_t object(void *found, const char *version, int32_t pipe = -1, int32_t user = -1);
	// Forgets the objects of a released pipe, or of one user on it; 0 stands for any.
	void forget(int32_t pipe, int32_t user) const
	{
		std::lock_guard lock(steam_mutex);
		std::erase_if(steam_objects, [&](const auto &entry) {
			const auto &object = entry.second;
			return object.pipe != -1 && (!pipe || object.pipe == pipe) && (!user || object.user == user);
		});
	}
	// A function pointer the bridge does not carry: Steam gets none, and the program's request is noted once.
	void *unbridged(uint64_t function, const char *what) const
	{
		static std::once_flag noted;
		if (function)
			std::call_once(noted, [&] { std::fprintf(stderr, "raven: steamclient64.dll: %s are not bridged\n", what); });
		return nullptr;
	}
	// A string Steam returns, into the guest's buffer named by the words at `index`: its size with the terminator, 0 for none.
	uint64_t put_text(const char *text, size_t index) const
	{
		if (!text)
			return 0;
		const size_t size = std::strlen(text) + 1;
		if (word(index))
			api.write(word(index), std::span(reinterpret_cast<const uint8_t *>(text), std::min<size_t>(size, word(index + 1))));
		return size;
	}
	// ISteamUtils::GetAPICallResult(call, buffer, size, id, failed), with the result in the guest's layout.
	uint64_t call_result(size_t slot);

private:
	ApiCall &api;
	const NativePaths &paths;
	void *self;
	std::vector<uint64_t> words;
};

uint32_t steam_callback_registered(int32_t) { return 1; }
void steam_post_result() {}

#include "steam_methods.inc"

uint64_t SteamCall::object(void *found, const char *version, int32_t pipe, int32_t user)
{
	if (!found || !version)
		return 0;
	for (uint32_t index = 0; index < std::size(steam_interfaces); ++index)
		if (!std::strcmp(steam_interfaces[index].version, version)) {
			std::lock_guard lock(steam_mutex);
			steam_objects[reinterpret_cast<uint64_t>(found)] = {index, pipe, user};
			return reinterpret_cast<uint64_t>(found);
		}
	std::fprintf(stderr, "raven: steamclient64.dll: no bridge for interface %s\n", version);
	return 0;
}

const SteamCallbackLayout *callback_layout(int id, int size, bool windows)
{
	for (const auto &layout : steam_callback_layouts)
		if (layout.id == id && (windows ? layout.windows_size : layout.linux_size) == size)
			return &layout;
	return nullptr;
}

// Fetches a call result in Linux layout and leaves it in the guest's buffer in Windows layout.
template<typename Fetch> uint64_t api_result(ApiCall &api, uint64_t buffer, int32_t size, int32_t id, uint64_t failed, Fetch fetch)
{
	if (size < 0 || size_t(size) > largest_buffer)
		throw ApiFault{};
	const auto *layout = callback_layout(id, size, true);
	std::vector<uint8_t> result(std::max(layout ? layout->linux_size : size, 1));
	bool failure = false;
	const bool done = fetch(result.data(), layout ? layout->linux_size : size, &failure);
	if (done && buffer) {
		std::vector<uint8_t> windows(size);
		if (layout)
			layout->convert(windows.data(), result.data());
		else
			std::memcpy(windows.data(), result.data(), size);
		api.write(buffer, windows);
	}
	if (failed)
		api.store<uint8_t>(failed, failure);
	return done;
}

uint64_t SteamCall::call_result(size_t slot)
{
	return api_result(api, word(1), int32_t(word(2)), int32_t(word(3)), word(4), [&](void *result, int size, bool *failure) {
		return call<bool, uint64_t, void *, int32_t, int32_t, bool *>(slot, word(0), result, size, int32_t(word(3)), failure);
	});
}

// The host's Steam client is running: the process Steam records in ~/.steam/steam.pid is alive.
bool steam_running()
{
	const char *home = std::getenv("HOME");
	std::ifstream record(std::string(home ? home : "") + "/.steam/steam.pid");
	pid_t pid = 0;
	// Not kill(pid, 0): the confinement keeps signals from processes outside it.
	return record >> pid && pid > 0 && std::filesystem::exists("/proc/" + std::to_string(pid));
}

// A file's size and modification time, which every write changes.
std::string file_stamp(const std::filesystem::path &file)
{
	struct stat status{};
	return ::stat(file.c_str(), &status) ? std::string() :
		std::to_string(status.st_size) + " " + std::to_string(status.st_mtim.tv_sec) + "." + std::to_string(status.st_mtim.tv_nsec);
}

// A Steam game: Steam's API library beside the program, or the program wrapped by Steam's DRM (its .bind section).
// shortcut: a game that keeps steam_api64.dll in a folder of its own (Unreal, Unity) and has no DRM gets no ActiveProcess key; look
// for the library when it loads if such games must find Steam.
bool steam_program(KernelContext &context)
{
	for (const auto &section : context.entry.image.sections)
		if (section.name == ".bind")
			return true;
	const auto &image = context.launch.image_path;
	const auto library = context.paths.resolve(image.substr(0, image.find_last_of(u'\\') + 1) + u"steam_api64.dll");
	return library && library->exists;
}

}

void register_steam_service(ApiRegistry &registry, KernelContext &context, NativeRegistry &hive)
{
	// steam_api64.dll and Steam's DRM find the client through the key the Windows Steam client keeps for its running process: while the
	// host's Steam runs, this process stands for that one, and the client library is the runtime's. A start a warm host forked ahead
	// writes it when its request comes: the start that left the host may have written its own pid after this one was forked.
	warm_when_ready([&context, &hive] {
		uint64_t key;
		uint32_t disposition;
		if (context.entry.image.is_64 && steam_running() && steam_program(context) &&
			!hive.create(0x80000001, u"Software\\Valve\\Steam\\ActiveProcess", key, disposition)) {
			// Steam's own Windows client goes where Proton puts it, for the loader to map beside the bridge (Steam's DRM checks the client
			// is Steam's); without it the bridge serves alone. A client the runtime did not copy there (a Windows Steam's) is never
			// overwritten and serves the same way: the runtime records the size and time of its copy, which any other write changes. A
			// copy with Steam's bytes is the runtime's, made before it kept the record.
			std::u16string library = u"C:\\Windows\\System32\\raven-steamclient.dll";
			const std::u16string folder = u"C:\\Program Files (x86)\\Steam";
			const char *home = std::getenv("HOME");
			const auto own = std::filesystem::path(home ? home : "") / ".steam/root/legacycompat/steamclient64.dll";
			const auto prefix = NativePrefix::from_environment().root();
			const auto copy = prefix / "drive_c/Program Files (x86)/Steam/steamclient64.dll", record = prefix / "steam-client-copy";
			std::string recorded;
			std::getline(std::ifstream(record), recorded);
			std::error_code error;
			const auto same = [&] {
				std::ifstream left(own, std::ios::binary), right(copy, std::ios::binary);
				return std::filesystem::file_size(own, error) == std::filesystem::file_size(copy, error) &&
					std::equal(std::istreambuf_iterator<char>(left), {}, std::istreambuf_iterator<char>(right), {});
			};
			if (std::filesystem::exists(own, error) && (!std::filesystem::exists(copy, error) || recorded == file_stamp(copy) || same())) {
				std::filesystem::create_directories(copy.parent_path(), error);
				std::filesystem::copy_file(own, copy, std::filesystem::copy_options::update_existing, error);
				if (!error)
					std::ofstream(record) << file_stamp(copy);
			}
			if (std::filesystem::is_regular_file(copy, error))
				library = folder + u"\\steamclient64.dll";
			const uint32_t pid = uint32_t(::getpid());
			const auto text = [&](const char16_t *name, const std::u16string &value) {
				hive.set(key, name, 1, std::span(reinterpret_cast<const uint8_t *>(value.c_str()), (value.size() + 1) * 2));
			};
			hive.set(key, u"pid", 4, std::span(reinterpret_cast<const uint8_t *>(&pid), sizeof pid));
			text(u"SteamClientDll64", library);
			text(u"SteamPath", folder);
			hive.close(key);
		}
	});
	// CreateInterface(version).
	registry.add("RavenSteamCreateInterface", 1, [&context](ApiCall &call) {
		const auto *steam = steam_library(context);
		if (!steam)
			return;
		const auto version = call.narrow(call[0], 256);
		int code = 0;
		SteamCall made(call, context.paths, nullptr, {});
		call.ret(made.object(steam->create(version.c_str(), &code), version.c_str()));
	});
	// RavenSteamCall(object, method, words, count): one method of an object handed out before.
	registry.add("RavenSteamCall", 4, [&paths = context.paths](ApiCall &call) {
		uint32_t interface_index;
		{
			std::lock_guard lock(steam_mutex);
			const auto found = steam_objects.find(call[0]);
			if (found == steam_objects.end())
				return call.ret(0);
			interface_index = found->second.interface_index;
		}
		const auto &known = steam_interfaces[interface_index];
		const uint32_t method = call.u32(1), count = call.u32(3);
		if (method < known.first || method >= known.first + known.count || count > 16)
			return call.ret(0);
		std::vector<uint64_t> words(count);
		for (uint32_t index = 0; index < count; ++index)
			words[index] = call.load<uint64_t>(call[2] + 8 * index);
		SteamCall made(call, paths, reinterpret_cast<void *>(call[0]), std::move(words));
		call.ret(steam_method(made, method));
	});
	// Steam_BGetCallback(pipe, CallbackMsg_t *): the message with the size of the guest's layout; RavenSteamCallbackData copies the data.
	registry.add("RavenSteamGetCallback", 2, [&context](ApiCall &call) {
		const auto *steam = steam_library(context);
		CallbackMessage message{};
		int32_t ignored = 0;
		const auto pipe = call.i32(0);
		if (!steam || !steam->get_callback(pipe, &message, &ignored))
			return call.ret(0);
		const auto *layout = callback_layout(message.id, message.size, false);
		std::vector<uint8_t> data(layout ? layout->windows_size : std::max(message.size, 0));
		if (layout)
			layout->convert(data.data(), message.data);
		else if (!data.empty())
			std::memcpy(data.data(), message.data, data.size());
		// SteamAPICallCompleted_t names the size of a call result, which the guest fetches in its own layout.
		if (message.id == 703 && data.size() >= 16) {
			int32_t id, size;
			std::memcpy(&id, data.data() + 8, 4);
			std::memcpy(&size, data.data() + 12, 4);
			if (const auto *result = callback_layout(id, size, false))
				std::memcpy(data.data() + 12, &result->windows_size, 4);
		}
		call.store(call[1], CallbackMessage{message.user, message.id, nullptr, int32_t(data.size())});
		std::lock_guard lock(steam_mutex);
		steam_callbacks[pipe] = std::move(data);
		call.ret(1);
	});
	registry.add("RavenSteamCallbackData", 3, [](ApiCall &call) {
		std::vector<uint8_t> data;
		{
			std::lock_guard lock(steam_mutex);
			if (const auto found = steam_callbacks.find(call.i32(0)); found != steam_callbacks.end())
				data = found->second;
		}
		data.resize(std::min<size_t>(data.size(), call.u32(2)));
		call.write(call[1], data);
	});
	registry.add("RavenSteamFreeLastCallback", 1, [&context](ApiCall &call) {
		{
			std::lock_guard lock(steam_mutex);
			steam_callbacks.erase(call.i32(0));
		}
		const auto *steam = steam_library(context);
		call.ret(steam && steam->free_callback(call.i32(0)));
	});
	// Steam_GetAPICallResult(pipe, call, buffer, size, id, failed).
	registry.add("RavenSteamGetAPICallResult", 6, [&context](ApiCall &call) {
		const auto *steam = steam_library(context);
		if (!steam)
			return call.ret(0);
		call.ret(api_result(call, call[2], call.i32(3), call.i32(4), call[5], [&](void *result, int size, bool *failure) {
			return steam->call_result(call.i32(0), call[1], result, size, call.i32(4), failure);
		}));
	});
	registry.add("RavenSteamReleaseThreadLocalMemory", 1, [&context](ApiCall &call) {
		if (const auto *steam = steam_library(context); steam && steam->release_memory)
			steam->release_memory(call.i32(0));
	});
	registry.add("RavenSteamIsKnownInterface", 1, [&context](ApiCall &call) {
		const auto *steam = steam_library(context);
		call.ret(steam && steam->known && steam->known(call.narrow(call[0], 256).c_str()));
	});
	registry.add("RavenSteamNotifyMissingInterface", 2, [&context](ApiCall &call) {
		if (const auto *steam = steam_library(context); steam && steam->missing)
			steam->missing(call.i32(0), call.narrow(call[1], 256).c_str());
	});
}

}
