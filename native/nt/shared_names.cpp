#include "shared_names.h"

#include "host_names.h"
#include "shared_file.h"
#include "text.h"

#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace raven {

namespace {

constexpr uint32_t first_number = 0xc000, last_number = 0xffff;

std::filesystem::path names_directory()
{
	const char *runtime = std::getenv("XDG_RUNTIME_DIR");
	const auto base = runtime && *runtime ? std::filesystem::path(runtime) : NativePrefix::from_environment().root();
	auto directory = base / ("raven-names-" + prefix_tag());
	std::error_code error;
	std::filesystem::create_directories(directory, error);
	return directory;
}

// The table's lock, which every look at it and every change of it takes, until the end of the scope.
struct TableLock {
	int descriptor;
	TableLock() : descriptor(lock_directory(names_directory())) {}
	~TableLock()
	{
		if (descriptor >= 0)
			::close(descriptor);
	}
	TableLock(const TableLock &) = delete;
	TableLock &operator=(const TableLock &) = delete;
};

bool same(const std::u16string &first, const std::u16string &second, bool folded)
{
	if (!folded || first.size() != second.size())
		return first == second;
	for (size_t at = 0; at < first.size(); ++at)
		if (fold_case(first[at]) != fold_case(second[at]))
			return false;
	return true;
}

// An entry in the file: its number, its references and its length, each two bytes with the references four, then the text.
void put(std::vector<uint8_t> &bytes, uint32_t value, size_t width)
{
	for (size_t at = 0; at < width; ++at)
		bytes.push_back(uint8_t(value >> (8 * at)));
}

uint32_t take(const std::vector<uint8_t> &bytes, size_t &at, size_t width)
{
	uint32_t value = 0;
	for (size_t index = 0; index < width; ++index)
		value |= uint32_t(bytes[at++]) << (8 * index);
	return value;
}

std::map<uint16_t, SharedNames::Entry> read_names(int file)
{
	std::map<uint16_t, SharedNames::Entry> names;
	struct stat state{};
	if (::fstat(file, &state) != 0 || state.st_size <= 0)
		return names;
	std::vector<uint8_t> bytes(size_t(state.st_size));
	if (::pread(file, bytes.data(), bytes.size(), 0) != ssize_t(bytes.size()))
		return names;
	for (size_t at = 0; at + 8 <= bytes.size();) {
		const auto number = uint16_t(take(bytes, at, 2));
		SharedNames::Entry entry;
		entry.references = take(bytes, at, 4);
		const size_t length = take(bytes, at, 2);
		if (at + length * 2 > bytes.size())
			break;
		for (size_t index = 0; index < length; ++index)
			entry.text.push_back(char16_t(take(bytes, at, 2)));
		names.emplace(number, std::move(entry));
	}
	return names;
}

void write_names(int file, const std::map<uint16_t, SharedNames::Entry> &names)
{
	std::vector<uint8_t> bytes;
	for (const auto &[number, entry] : names) {
		put(bytes, number, 2);
		put(bytes, entry.references, 4);
		put(bytes, uint32_t(entry.text.size()), 2);
		for (const auto character : entry.text)
			put(bytes, character, 2);
	}
	if (::pwrite(file, bytes.data(), bytes.size(), 0) == ssize_t(bytes.size()))
		(void)!::ftruncate(file, off_t(bytes.size()));
}

}

SharedNames::~SharedNames()
{
	if (file >= 0)
		::close(file);
}

void SharedNames::open()
{
	if (std::exchange(opened, true))
		return;
	const TableLock guard;
	file = ::open((names_directory() / table).c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
	if (file < 0)
		return;
	// Every process of the prefix keeps the file locked while it lives: one that gets it alone finds what an ended session left.
	if (::flock(file, LOCK_EX | LOCK_NB) == 0)
		(void)!::ftruncate(file, 0);
	while (::flock(file, LOCK_SH) != 0 && errno == EINTR) {}
}

void SharedNames::with_names(const std::function<bool(std::map<uint16_t, Entry> &)> &use)
{
	const std::lock_guard held(lock);
	open();
	if (file < 0) {
		use(own);
		return;
	}
	const TableLock guard;
	auto names = read_names(file);
	if (use(names))
		write_names(file, names);
}

uint16_t SharedNames::add(const std::u16string &text, bool folded)
{
	uint16_t number = 0;
	with_names([&](auto &names) {
		for (auto &[known, entry] : names)
			if (same(entry.text, text, folded)) {
				number = known;
				++entry.references;
				return true;
			}
		uint32_t free = first_number;
		for (const auto &[known, entry] : names) {
			if (known != free)
				break;
			++free;
		}
		if (free > last_number)
			return false;
		number = uint16_t(free);
		names.emplace(number, Entry{text, 1});
		return true;
	});
	return number;
}

uint16_t SharedNames::find(const std::u16string &text, bool folded)
{
	uint16_t number = 0;
	with_names([&](auto &names) {
		for (const auto &[known, entry] : names)
			if (same(entry.text, text, folded))
				number = known;
		return false;
	});
	return number;
}

bool SharedNames::release(uint16_t number)
{
	bool known = false;
	with_names([&](auto &names) {
		const auto found = names.find(number);
		known = found != names.end();
		if (known && --found->second.references == 0)
			names.erase(found);
		return known;
	});
	return known;
}

std::optional<SharedNames::Entry> SharedNames::entry(uint16_t number)
{
	std::optional<Entry> known;
	with_names([&](auto &names) {
		if (const auto found = names.find(number); found != names.end())
			known = found->second;
		return false;
	});
	return known;
}

std::optional<std::u16string> SharedNames::name(uint16_t number)
{
	const auto known = entry(number);
	return known ? std::optional(known->text) : std::nullopt;
}

SharedNames &registered_names()
{
	static SharedNames names("registered");
	return names;
}

SharedNames &global_atoms()
{
	static SharedNames names("atoms");
	return names;
}

}
