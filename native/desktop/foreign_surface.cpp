#include "foreign_surface.h"

#include "shared_pixels.h"
#include "nt/desktop_lock.h"
#include "nt/host_names.h"
#include "nt/prefix.h"
#include "nt/sandbox.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>
#include <vector>
#include <mutex>
#include <pthread.h>
#include <signal.h>
#include <string>
#include <string_view>
#include <thread>

#include <fcntl.h>
#include <sys/mman.h>
#include <poll.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace raven {

namespace {

constexpr size_t header_size = 4096;
constexpr uint32_t surface_magic = 0x52574653;

// The directory is the same for the whole life of the process; it is made the first time it is asked for.
const std::filesystem::path &window_directory()
{
	static const std::filesystem::path directory = [] {
		std::filesystem::path base;
		if (const char *runtime = std::getenv("XDG_RUNTIME_DIR"); runtime && *runtime)
			base = runtime;
		else
			base = NativePrefix::from_environment().root();
		auto made = base / ("raven-windows-" + prefix_tag());
		std::error_code error;
		std::filesystem::create_directories(made, error);
		return made;
	}();
	return directory;
}

// The records of the windows themselves (.window) live in a directory of their own inside it: a watch of the directory sees
// only what the processes send and post each other and the pixels they draw, not each window a process makes, moves or retitles.
const std::filesystem::path &window_records()
{
	static const std::filesystem::path directory = [] {
		auto made = window_directory() / "windows";
		std::error_code error;
		std::filesystem::create_directories(made, error);
		return made;
	}();
	return directory;
}

std::string window_name(uint64_t window)
{
	char text[17];
	std::snprintf(text, sizeof(text), "%08llx", static_cast<unsigned long long>(window & 0xffffffffULL));
	return text;
}

std::string drawing_name(uint64_t window, uint32_t drawer)
{
	return drawer ? window_name(window) + '-' + std::to_string(drawer) : window_name(window);
}

}

uint64_t window_handle_base()
{
	// Sixteen bits of window number under a tag from the process id; the tag stays clear of the low handles other objects use.
	static const uint64_t base = uint64_t((uint32_t(::getpid()) % 0x7ef0) + 0x100) << 16;
	return base;
}

// Removes what processes that ended without withdrawing their windows left: a window whose owner is gone, and pixels without a window.
static void sweep_windows(const std::filesystem::path &directory, const std::filesystem::path &records)
{
	std::error_code error;
	std::vector<std::filesystem::path> stale;
	for (const auto &entry : std::filesystem::directory_iterator(records, error)) {
		const auto path = entry.path();
		if (path.extension() != ".window")
			continue;
		std::ifstream input(path);
		long owner = 0;
		// One still empty belongs to a window that is being made.
		if (input.peek() == std::ifstream::traits_type::eof())
			continue;
		if ((input >> owner) && owner > 0 && !(::kill(pid_t(owner), 0) != 0 && errno == ESRCH))
			continue;
		stale.push_back(path);
		stale.push_back(std::filesystem::path(path).replace_extension(".traits"));
		stale.push_back(directory / path.filename().replace_extension(".pixels"));
		stale.push_back(directory / path.filename().replace_extension(".drawing"));
	}
	for (const auto &entry : std::filesystem::directory_iterator(directory, error)) {
		const auto path = entry.path();
		const auto record = records / (path.filename().string().substr(0, 8) + ".window");
		if ((path.extension() == ".pixels" || path.extension() == ".drawing") && !std::filesystem::exists(record, error)) {
			stale.push_back(path);
		} else if (path.extension() == ".post" || path.extension() == ".posting" || path.extension() == ".send" || path.extension() == ".sending" ||
			path.extension() == ".reply" || path.extension() == ".replying") {
			// Messages for a window no longer there, or half written by a poster that ended.
			if (!std::filesystem::exists(record, error))
				stale.push_back(path);
		}
	}
	for (const auto &path : stale)
		std::filesystem::remove(path, error);
}

// How many times the window directory was written while the desktop lock was held whole, told at the end with RAVEN_TRACE_DESKTOP_FILES:
// every thread that draws or changes a window of its own would wait for the disk.
namespace {
struct LockedWrites {
	std::atomic<uint64_t> count{0};
	void note()
	{
		if (desktop_lock().held_whole())
			count.fetch_add(1, std::memory_order_relaxed);
	}
	~LockedWrites()
	{
		if (std::getenv("RAVEN_TRACE_DESKTOP_FILES"))
			std::fprintf(stderr, "desktop: window files written under the desktop lock %llu times\n", (unsigned long long)count.load());
	}
};
LockedWrites locked_writes;

// A window's record: the owner and the client size in the first line, then its traits once they are known.
struct WindowRecord {
	std::string size, traits;
	// The file as it was last written: a window is given the same traits again and again while it is made and shown.
	std::string written;
};
std::mutex written_lock;
// Never destroyed: a thread still at work while the process ends may close a window.
std::map<uint64_t, WindowRecord> &window_record = *new std::map<uint64_t, WindowRecord>;

bool write_whole(const std::string &path, int flags, const std::string &text)
{
	const int descriptor = ::open(path.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC | flags, 0644);
	if (descriptor < 0)
		return false;
	const bool whole = ::write(descriptor, text.data(), text.size()) == ssize_t(text.size());
	return ::close(descriptor) == 0 && whole;
}

// Under written_lock. The first record is written in place, as nothing knows the window yet and an empty file names none; a later one
// takes the place of the file whole.
void write_record(uint64_t window, WindowRecord &record)
{
	const auto text = record.size + record.traits;
	if (record.size.empty() || record.written == text)
		return;
	const auto path = (window_records() / (window_name(window) + ".window")).string();
	bool done = record.written.empty() && write_whole(path, O_EXCL, text);
	if (!done) {
		const auto temporary = path + '.' + std::to_string(::getpid());
		done = write_whole(temporary, O_TRUNC, text) && ::rename(temporary.c_str(), path.c_str()) == 0;
	}
	// What could not be written is tried again with the next change.
	record.written = done ? text : std::string();
}

std::string traits_text(const ForeignWindowTraits &traits)
{
	return std::to_string(traits.style) + ' ' + std::to_string(traits.ex_style) + ' ' + std::to_string(traits.parent) +
		(traits.visible ? " 1\n" : " 0\n") + traits.class_name + '\n' + traits.title;
}
}

void publish_window(uint64_t window, uint32_t width, uint32_t height, const ForeignWindowTraits *traits)
{
	locked_writes.note();
	// The windows of the runtime's control panel and file dialog are not shown to other programs: none can find them, send them a message
	// or draw into them.
	if (sandbox().trusted())
		return;
	static std::once_flag swept;
	std::call_once(swept, [] { sweep_windows(window_directory(), window_records()); });
	const std::lock_guard guard(written_lock);
	auto &record = window_record[window];
	record.size = std::to_string(::getpid()) + ' ' + std::to_string(width) + ' ' + std::to_string(height) + '\n';
	if (traits)
		record.traits = traits_text(*traits);
	write_record(window, record);
}

void withdraw_window(uint64_t window)
{
	locked_writes.note();
	const std::lock_guard guard(written_lock);
	window_record.erase(window);
	std::error_code error;
	std::filesystem::remove(window_records() / (window_name(window) + ".window"), error);
	std::filesystem::remove(window_directory() / (window_name(window) + ".pixels"), error);
	std::filesystem::remove(window_directory() / (window_name(window) + ".drawing"), error);
}

void publish_window_traits(uint64_t window, const ForeignWindowTraits &traits)
{
	locked_writes.note();
	if (sandbox().trusted())
		return;
	const std::lock_guard guard(written_lock);
	auto &record = window_record[window];
	record.traits = traits_text(traits);
	write_record(window, record);
}

struct ForeignRecord {
	long owner = 0;
	uint32_t width = 0, height = 0;
};

static std::optional<ForeignRecord> foreign_record(uint64_t window)
{
	std::ifstream input(window_records() / (window_name(window) + ".window"));
	ForeignRecord record;
	if (!(input >> record.owner >> record.width >> record.height) || record.owner <= 0 || record.owner == ::getpid())
		return std::nullopt;
	if (::kill(pid_t(record.owner), 0) != 0 && errno == ESRCH)
		return std::nullopt;
	return record;
}

std::optional<std::pair<uint32_t, uint32_t>> foreign_window_size(uint64_t window)
{
	const auto record = foreign_record(window);
	if (!record)
		return std::nullopt;
	return std::make_pair(record->width, record->height);
}

std::optional<ForeignWindowTraits> foreign_window_traits(uint64_t window)
{
	if (!foreign_record(window))
		return std::nullopt;
	std::ifstream input(window_records() / (window_name(window) + ".window"));
	ForeignWindowTraits traits;
	std::string first;
	// The traits follow the line with the owner and the size.
	if (!std::getline(input, first) || !std::getline(input, first))
		return std::nullopt;
	std::istringstream fields(first);
	int visible = 0;
	if (!(fields >> traits.style >> traits.ex_style >> traits.parent >> visible))
		return std::nullopt;
	traits.visible = visible != 0;
	std::getline(input, traits.class_name);
	// The title is the rest of the file, line breaks and all.
	traits.title.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
	return traits;
}

bool post_foreign_message(uint64_t window, uint32_t message, uint64_t wparam, uint64_t lparam, const std::vector<uint8_t> &data)
{
	if (!foreign_record(window))
		return false;
	static std::atomic<uint64_t> sequence{0};
	char name[64];
	// Window, poster and a running count, all of fixed width, so the names of one poster sort in the order it posted.
	std::snprintf(name, sizeof(name), "%s.%08x.%016llx", window_name(window).c_str(), unsigned(::getpid()),
		static_cast<unsigned long long>(sequence++));
	const auto final_path = window_directory() / (std::string(name) + ".post");
	const auto temporary = window_directory() / (std::string(name) + ".posting");
	{
		std::ofstream output(temporary, std::ios::trunc | std::ios::binary);
		output << message << ' ' << wparam << ' ' << lparam << ' ' << data.size() << '\n';
		output.write(reinterpret_cast<const char *>(data.data()), std::streamsize(data.size()));
		if (!output)
			return false;
	}
	std::error_code error;
	std::filesystem::rename(temporary, final_path, error);
	return !error;
}

void take_foreign_messages(const std::function<bool(uint64_t)> &owned,
	const std::function<void(uint64_t, uint32_t, uint64_t, uint64_t, const std::vector<uint8_t> &)> &use)
{
	std::vector<std::filesystem::path> posted;
	std::error_code error;
	for (const auto &entry : std::filesystem::directory_iterator(window_directory(), error))
		if (entry.path().extension() == ".post")
			posted.push_back(entry.path());
	std::sort(posted.begin(), posted.end());
	for (const auto &path : posted) {
		const auto name = path.filename().string();
		char *end = nullptr;
		const auto window = std::strtoull(name.c_str(), &end, 16);
		if (name.size() < 9 || name[8] != '.' || end != name.c_str() + 8 || !owned(window))
			continue;
		std::ifstream input(path, std::ios::binary);
		uint32_t message = 0;
		uint64_t wparam = 0, lparam = 0, size = 0;
		std::vector<uint8_t> data;
		bool read = bool(input >> message >> wparam >> lparam >> size) && size <= (64U << 20);
		if (read && size) {
			input.ignore(1);
			data.resize(size);
			input.read(reinterpret_cast<char *>(data.data()), std::streamsize(size));
			read = input.gcount() == std::streamsize(size);
		}
		input.close();
		std::filesystem::remove(path, error);
		if (read)
			use(window, message, wparam, lparam, data);
	}
}

std::vector<std::pair<uint64_t, uint32_t>> foreign_messages_waiting(const std::function<bool(uint64_t)> &owned)
{
	std::vector<std::pair<uint64_t, uint32_t>> waiting;
	std::error_code error;
	for (const auto &entry : std::filesystem::directory_iterator(window_directory(), error)) {
		const auto extension = entry.path().extension();
		const auto name = entry.path().filename().string();
		char *end = nullptr;
		const auto window = std::strtoull(name.c_str(), &end, 16);
		if ((extension != ".send" && extension != ".post") || name.size() < 9 || name[8] != '.' || end != name.c_str() + 8 || !owned(window))
			continue;
		waiting.emplace_back(window, extension == ".send" ? 0x40U : 0x108U);
	}
	return waiting;
}

// Leaves a message for the owner of a window in a file of its own, whose name without the extension comes back; empty when it cannot be
// left. The owner answers it when `answered` says that the sender waits.
static std::filesystem::path leave_sent_message(uint64_t window, uint32_t message, uint64_t wparam, uint64_t lparam, const std::vector<uint8_t> &data, bool answered)
{
	if (!foreign_record(window))
		return {};
	static std::atomic<uint64_t> sequence{0};
	char name[64];
	std::snprintf(name, sizeof(name), "%s.%08x.%016llx", window_name(window).c_str(), unsigned(::getpid()),
		static_cast<unsigned long long>(sequence++));
	const auto stem = window_directory() / name;
	const auto temporary = std::filesystem::path(stem.string() + ".sending");
	{
		std::ofstream output(temporary, std::ios::trunc | std::ios::binary);
		output << message << ' ' << wparam << ' ' << lparam << ' ' << answered << ' ' << data.size() << '\n';
		output.write(reinterpret_cast<const char *>(data.data()), std::streamsize(data.size()));
		if (!output)
			return {};
	}
	std::error_code error;
	std::filesystem::rename(temporary, std::filesystem::path(stem.string() + ".send"), error);
	return error ? std::filesystem::path{} : stem;
}

bool notify_foreign_message(uint64_t window, uint32_t message, uint64_t wparam, uint64_t lparam)
{
	return !leave_sent_message(window, message, wparam, lparam, {}, false).empty();
}

std::optional<uint64_t> send_foreign_message(uint64_t window, uint32_t message, uint64_t wparam, uint64_t lparam, const std::vector<uint8_t> &data,
	std::chrono::milliseconds timeout, const std::function<void()> &meanwhile)
{
	const auto stem = leave_sent_message(window, message, wparam, lparam, data, true);
	if (stem.empty())
		return std::nullopt;
	const auto request = std::filesystem::path(stem.string() + ".send"), reply = std::filesystem::path(stem.string() + ".reply");
	std::error_code error;
	// The owner answers from its message loop; this thread looks for the answer until the time is up or the owner is gone.
	const auto deadline = std::chrono::steady_clock::now() + timeout;
	for (unsigned round = 0;; ++round) {
		std::ifstream input(reply);
		uint64_t result = 0;
		if (input >> result) {
			input.close();
			std::filesystem::remove(reply, error);
			return result;
		}
		if (std::chrono::steady_clock::now() >= deadline || (round % 64 == 63 && !foreign_record(window)))
			break;
		if (meanwhile)
			meanwhile();
		::usleep(round < 100 ? 200 : 2000);
	}
	// A request the owner has not taken yet is taken back; one it took may still be answered, and the sweep removes that answer.
	std::filesystem::remove(request, error);
	return std::nullopt;
}

void take_foreign_sends(const std::function<bool(uint64_t)> &owned,
	const std::function<uint64_t(uint64_t, uint32_t, uint64_t, uint64_t, const std::vector<uint8_t> &, bool)> &use)
{
	std::vector<std::filesystem::path> sent;
	std::error_code error;
	for (const auto &entry : std::filesystem::directory_iterator(window_directory(), error))
		if (entry.path().extension() == ".send")
			sent.push_back(entry.path());
	std::sort(sent.begin(), sent.end());
	for (const auto &path : sent) {
		const auto name = path.filename().string();
		char *end = nullptr;
		const auto window = std::strtoull(name.c_str(), &end, 16);
		if (name.size() < 9 || name[8] != '.' || end != name.c_str() + 8 || !owned(window))
			continue;
		std::ifstream input(path, std::ios::binary);
		uint32_t message = 0;
		uint64_t wparam = 0, lparam = 0, size = 0;
		bool answered = true;
		if (!(input >> message >> wparam >> lparam >> answered >> size) || size > (64U << 20)) {
			std::filesystem::remove(path, error);
			continue;
		}
		input.ignore(1);
		std::vector<uint8_t> data(size);
		input.read(reinterpret_cast<char *>(data.data()), std::streamsize(size));
		const bool complete = input.gcount() == std::streamsize(size);
		input.close();
		// Taking the request away first tells a sender that gave up that its answer is coming anyway.
		std::filesystem::remove(path, error);
		if (error || !complete)
			continue;
		const auto result = use(window, message, wparam, lparam, data, answered);
		if (!answered)
			continue;
		const auto stem = std::filesystem::path(path).replace_extension("");
		const auto temporary = std::filesystem::path(stem.string() + ".replying");
		{
			std::ofstream output(temporary, std::ios::trunc);
			output << result << '\n';
		}
		std::filesystem::rename(temporary, std::filesystem::path(stem.string() + ".reply"), error);
	}
}

std::vector<uint64_t> foreign_windows()
{
	std::vector<uint64_t> found;
	std::error_code error;
	for (const auto &entry : std::filesystem::directory_iterator(window_records(), error)) {
		const auto path = entry.path();
		if (path.extension() != ".window")
			continue;
		const auto stem = path.stem().string();
		char *end = nullptr;
		const auto low = std::strtoull(stem.c_str(), &end, 16);
		if (stem.size() != 8 || !end || *end)
			continue;
		// A handle keeps its process tag in the bits above the low word the name carries; window handles fit in those 32 bits.
		if (foreign_record(low))
			found.push_back(low);
	}
	return found;
}

std::optional<uint32_t> foreign_window_owner(uint64_t window)
{
	const auto record = foreign_record(window);
	if (!record)
		return std::nullopt;
	return uint32_t(record->owner);
}

std::shared_ptr<ForeignSurface> ForeignSurface::open_for_drawing(uint64_t window, uint32_t width, uint32_t height, uint32_t drawer)
{
	if (!width || !height || width > 16384 || height > 16384)
		return nullptr;
	// Pixels with no frame yet are made under a name of their own and take the window's name with their first frame: the owner looks at
	// a window not drawn yet only when the directory changed, and a frame written into pixels already there changes nothing in it.
	// Every drawer of the window opens the same file under either name, so a swap chain made again before its first frame shares it.
	const auto path = window_directory() / (drawing_name(window, drawer) + ".pixels");
	const auto drawing = window_directory() / (drawing_name(window, drawer) + ".drawing");
	int file = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
	bool shown = file >= 0;
	if (!shown)
		file = ::open(drawing.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	if (file < 0)
		return nullptr;
	const size_t bytes = (size_t(width) * height * 4 + 4095) & ~size_t(4095);
	struct stat status{};
	if (::fstat(file, &status) != 0 || (size_t(status.st_size) < header_size + bytes && ::ftruncate(file, off_t(header_size + bytes)) != 0)) {
		::close(file);
		return nullptr;
	}
	void *mapped = ::mmap(nullptr, header_size, PROT_READ | PROT_WRITE, MAP_SHARED, file, 0);
	if (mapped == MAP_FAILED) {
		::close(file);
		return nullptr;
	}
	auto surface = std::shared_ptr<ForeignSurface>(new ForeignSurface());
	surface->file = file;
	surface->header = static_cast<uint32_t *>(mapped);
	surface->width = width;
	surface->height = height;
	if (!shown) {
		surface->drawing = drawing;
		surface->path = path;
	}
	try {
		surface->pixels = std::make_shared<SharedPixels>(file, header_size, bytes);
	} catch (...) {
		return nullptr;
	}
	// The size in the header stays that of the frame the pixels hold until publish_frame: the owner may take that frame again.
	surface->header[0] = surface_magic;
	return surface;
}

ForeignSurface::~ForeignSurface()
{
	if (header)
		::munmap(header, header_size);
	if (file >= 0)
		::close(file);
}

void ForeignSurface::publish_frame()
{
	if (!header)
		return;
	header[1] = width;
	header[2] = height;
	std::atomic_ref<uint32_t>(header[3]).fetch_add(1, std::memory_order_release);
	// The first frame shows the pixels under the window's name; another drawer of the same file may have done it already.
	if (!drawing.empty() && (::rename(drawing.c_str(), path.c_str()) == 0 || errno == ENOENT))
		drawing.clear();
}

// The changes of the windows directory counted so far, and whether a host thread counts them (see foreign_frames_stamp): not yet, being
// started, yes, or it cannot. The count is odd while the thread reads the kernel's events.
static std::atomic<uint64_t> foreign_changes{2};

// Whether the kernel's events tell of a change the stamp stands for: a message posted or sent, a reply, a frame drawn. That a window
// appears, goes, or changes its traits is news to no reader of the stamp: its records are written in a directory of their own, which
// the watch does not see, or a program's own windows would bring events each time one opens or closes, and every thread of it would
// take the desktop whole at its next look at its queue while the watch had not read them yet.
static bool foreign_news(const char *events, size_t size)
{
	for (size_t at = 0; at + sizeof(inotify_event) <= size;) {
		const auto *event = reinterpret_cast<const inotify_event *>(events + at);
		at += sizeof(inotify_event) + event->len;
		if (event->mask & IN_Q_OVERFLOW || !event->len)
			return true;
		// Every file there is a message or pixels; the directory of the window records is made once.
		if (std::string_view(event->name) != "windows")
			return true;
	}
	return false;
}
enum class ForeignWatch { none, starting, running, unavailable };
static std::atomic<ForeignWatch> foreign_watch{ForeignWatch::none};
static std::atomic<int> foreign_watch_descriptor{-1};
// What the watch thread calls after it counted a change, set once for the process; one it replaces stays, as the thread may be calling it.
static std::atomic<std::function<void()> *> foreign_nudge{nullptr};

void set_foreign_nudge(std::function<void()> nudge)
{
	foreign_nudge.store(new std::function<void()>(std::move(nudge)), std::memory_order_release);
}

static bool watching_foreign_changes()
{
	auto state = foreign_watch.load(std::memory_order_acquire);
	if (state != ForeignWatch::none)
		return state == ForeignWatch::running;
	if (!foreign_watch.compare_exchange_strong(state, ForeignWatch::starting, std::memory_order_acq_rel))
		return state == ForeignWatch::running;
	// A child the runtime forks without a new program keeps the watch's descriptor but not its thread: it starts its own.
	static const bool forks_handled = [] {
		return ::pthread_atfork(nullptr, nullptr, [] {
			if (const int descriptor = foreign_watch_descriptor.exchange(-1); descriptor >= 0)
				::close(descriptor);
			// A fork while the parent's thread read events leaves the count odd: the child's starts even and new.
			foreign_changes.store((foreign_changes.load(std::memory_order_relaxed) | 1) + 1, std::memory_order_relaxed);
			foreign_watch.store(ForeignWatch::none, std::memory_order_release);
		}) == 0;
	}();
	// The directory of the window records is there before the watch, so the program's first window is no event for it.
	window_records();
	const int watch = forks_handled ? ::inotify_init1(IN_CLOEXEC) : -1;
	if (watch < 0 || ::inotify_add_watch(watch, window_directory().c_str(), IN_CREATE | IN_MOVED_TO | IN_MOVED_FROM | IN_DELETE) < 0) {
		if (watch >= 0)
			::close(watch);
		foreign_watch.store(ForeignWatch::unavailable, std::memory_order_release);
		return false;
	}
	foreign_watch_descriptor.store(watch, std::memory_order_release);
	foreign_watch.store(ForeignWatch::running, std::memory_order_release);
	try {
		std::thread([watch] {
			alignas(inotify_event) char events[4096];
			for (;;) {
				pollfd ready{watch, POLLIN, 0};
				if (::poll(&ready, 1, -1) < 0) {
					if (errno == EINTR)
						continue;
					break;
				}
				foreign_changes.fetch_add(1, std::memory_order_release);
				const auto taken = ::read(watch, events, sizeof events);
				// Events that are no news leave the count as it was, so the stamp is the same once the thread read them.
				const bool news = taken <= 0 || foreign_news(events, size_t(taken));
				if (news)
					foreign_changes.fetch_add(1, std::memory_order_release);
				else
					foreign_changes.fetch_sub(1, std::memory_order_release);
				if (taken < 0 && errno == EINTR)
					continue;
				if (taken <= 0)
					break;
				if (!news)
					continue;
				// A thread waiting for its messages looks at them again at once, not at its next look up to 20 ms later.
				if (const auto *nudge = foreign_nudge.load(std::memory_order_acquire))
					(*nudge)();
			}
			// A watch that fails leaves the stamp to the directory's time, as when it could not be had.
			foreign_watch.store(ForeignWatch::unavailable, std::memory_order_release);
		}).detach();
	} catch (const std::system_error &) {
		foreign_watch.store(ForeignWatch::unavailable, std::memory_order_release);
		return false;
	}
	return true;
}

uint64_t foreign_frames_stamp()
{
	// The directory changes when a window of another program appears or goes, or one of them is sent or posted a message. Programs
	// poll their queues thousands of times a second and each poll asks for this: a host thread of its own waits for the changes and
	// counts them, so a poll reads a number instead of asking the file system, which it does only while the watch cannot be had.
	// The thread counts a change only after it woke, so events the kernel holds and the thread is still reading give a new number at each
	// call: a message another process posted is seen as soon as its post returned.
	if (watching_foreign_changes()) {
		int pending = 0;
		::ioctl(foreign_watch_descriptor.load(std::memory_order_acquire), FIONREAD, &pending);
		const auto count = foreign_changes.load(std::memory_order_acquire);
		static std::atomic<uint64_t> unsettled{0};
		return pending > 0 || count & 1 ? 1ULL << 63 | unsettled.fetch_add(1, std::memory_order_relaxed) : count;
	}
	struct stat status{};
	if (::stat(window_directory().c_str(), &status) != 0)
		return 0;
	return uint64_t(status.st_mtim.tv_sec) * 1000000000ULL + uint64_t(status.st_mtim.tv_nsec);
}

int foreign_frames_descriptor()
{
	static const int descriptor = [] {
		// A window of another process that appears or goes wakes the thread as its pixels do.
		const int watch = ::inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
		if (watch >= 0 && (::inotify_add_watch(watch, window_directory().c_str(), IN_CREATE | IN_MOVED_TO | IN_DELETE) < 0 ||
			::inotify_add_watch(watch, window_records().c_str(), IN_CREATE | IN_MOVED_TO | IN_DELETE) < 0)) {
			::close(watch);
			return -1;
		}
		return watch;
	}();
	return descriptor;
}

void drain_foreign_frames_descriptor()
{
	alignas(inotify_event) char events[4096];
	const int descriptor = foreign_frames_descriptor();
	// A thread woken by the change sees it in the stamp at once: the watch still holds the change or counts it (foreign_frames_stamp).
	while (descriptor >= 0 && ::read(descriptor, events, sizeof events) > 0) {}
}

void withdraw_drawing(uint64_t window, uint32_t drawer)
{
	std::error_code error;
	std::filesystem::remove(window_directory() / (drawing_name(window, drawer) + ".pixels"), error);
	std::filesystem::remove(window_directory() / (drawing_name(window, drawer) + ".drawing"), error);
}

bool take_foreign_frame(uint64_t window, uint32_t &seen, const std::function<void(const uint8_t *, uint32_t, uint32_t)> &use, uint32_t drawer)
{
	const auto path = window_directory() / (drawing_name(window, drawer) + ".pixels");
	const int file = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
	if (file < 0)
		return false;
	struct stat status{};
	bool taken = false;
	if (::fstat(file, &status) == 0 && size_t(status.st_size) > header_size) {
		void *mapped = ::mmap(nullptr, size_t(status.st_size), PROT_READ, MAP_SHARED, file, 0);
		if (mapped != MAP_FAILED) {
			const auto *header = static_cast<const uint32_t *>(mapped);
			const uint32_t sequence = std::atomic_ref<const uint32_t>(header[3]).load(std::memory_order_acquire);
			const uint32_t width = header[1], height = header[2];
			if (header[0] == surface_magic && sequence && sequence != seen && width && height &&
				header_size + size_t(width) * height * 4 <= size_t(status.st_size)) {
				use(static_cast<const uint8_t *>(mapped) + header_size, width, height);
				seen = sequence;
				taken = true;
			}
			::munmap(mapped, size_t(status.st_size));
		}
	}
	::close(file);
	return taken;
}

}
