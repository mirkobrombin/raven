#include "font_index.h"

#include <chrono>
#include <cstring>
#include <fstream>
#include <iterator>
#include <sys/stat.h>
#include <unistd.h>

namespace raven {

namespace {

constexpr std::string_view mark = "raven fonts 1\n";

FontIndex::Stand stand_of(const char *path)
{
	struct stat status{};
	if (::stat(path, &status))
		return {};
	// A folder's size says nothing; the time of the last change of its entries, unlike that of a file's bytes, no program can set back.
	return {S_ISDIR(status.st_mode) ? 0 : int64_t(status.st_size), int64_t(status.st_ctim.tv_sec) * 1'000'000'000 + status.st_ctim.tv_nsec};
}

void put(std::string &out, const void *data, size_t size) { out.append(static_cast<const char *>(data), size); }

void put_block(std::string &out, std::string_view block)
{
	const uint64_t size = block.size();
	put(out, &size, sizeof size);
	out.append(block);
}

bool take(std::string_view &in, void *data, size_t size)
{
	if (in.size() < size)
		return false;
	std::memcpy(data, in.data(), size);
	in.remove_prefix(size);
	return true;
}

std::optional<std::string_view> take_block(std::string_view &in)
{
	uint64_t size = 0;
	if (!take(in, &size, sizeof size) || in.size() < size)
		return std::nullopt;
	const auto block = in.substr(0, size_t(size));
	in.remove_prefix(size_t(size));
	return block;
}

}

std::optional<std::vector<uint8_t>> FontIndex::load(const std::filesystem::path &file, std::string_view about)
{
	std::ifstream input(file, std::ios::binary);
	const std::string text{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
	std::string_view in = text;
	if (!in.starts_with(mark))
		return std::nullopt;
	in.remove_prefix(mark.size());
	uint64_t count = 0;
	if (take_block(in) != about || !take(in, &count, sizeof count))
		return std::nullopt;
	for (; count; --count) {
		const auto path = take_block(in);
		Stand known;
		if (!path || !take(in, &known, sizeof known) || stand_of(std::string(*path).c_str()) != known)
			return std::nullopt;
	}
	const auto facts = take_block(in);
	if (!facts || !in.empty())
		return std::nullopt;
	return std::vector<uint8_t>(facts->begin(), facts->end());
}

void FontIndex::saw(const std::filesystem::path &path)
{
	places.emplace_back(path.string(), stand_of(path.c_str()));
}

void FontIndex::save(const std::filesystem::path &file, std::string_view about, std::span<const uint8_t> facts) const
{
	std::string out(mark);
	put_block(out, about);
	const uint64_t count = places.size();
	put(out, &count, sizeof count);
	// A place that changed a moment ago may change again within the same tick of the file system's clock, and nothing would tell.
	const int64_t settled = std::chrono::duration_cast<std::chrono::nanoseconds>(
		(std::chrono::system_clock::now() - std::chrono::seconds(2)).time_since_epoch()).count();
	for (const auto &[path, stand] : places) {
		if (stand.changed > settled)
			return;
		put_block(out, path);
		put(out, &stand, sizeof stand);
	}
	put_block(out, {reinterpret_cast<const char *>(facts.data()), facts.size()});
	// Put in place whole: other programs of the prefix read it meanwhile.
	const std::filesystem::path partial = file.string() + "." + std::to_string(::getpid());
	std::ofstream output(partial, std::ios::binary | std::ios::trunc);
	output << out;
	output.close();
	std::error_code error;
	if (output)
		std::filesystem::rename(partial, file, error);
	if (!output || error)
		std::filesystem::remove(partial, error);
}

}
