#include "snapshot.h"

#include "pe/in_parallel.h"

#include <algorithm>
#include <cctype>
#include <ctime>
#include <stdexcept>

namespace raven {

namespace {

// What to copy of a tree: all of it, or only the files right in it or only its folders.
enum class Part { all, files, folders };

// Copies a tree: directories, symbolic links, and files with their modification times, which the next snapshot compares.
void copy_tree(const std::filesystem::path &from, const std::filesystem::path &to, const std::filesystem::path &previous, Part part = Part::all)
{
	std::filesystem::create_directories(to);
	const auto relative = [&](const std::filesystem::directory_entry &entry) {
		const std::string_view path = entry.path().native();
		return std::filesystem::path(path.substr(path.find_first_not_of('/', from.native().size())));
	};
	std::vector<std::filesystem::directory_entry> files;
	for (auto walk = std::filesystem::recursive_directory_iterator(from, std::filesystem::directory_options::skip_permission_denied);
		walk != std::filesystem::recursive_directory_iterator(); ++walk) {
		std::error_code error;
		const bool folder = !walk->is_symlink(error) && walk->is_directory(error);
		if (walk.depth() == 0 && part != Part::all && folder != (part == Part::folders)) {
			walk.disable_recursion_pending();
			continue;
		}
		if (walk->is_symlink(error))
			std::filesystem::copy_symlink(walk->path(), to / relative(*walk));
		else if (folder)
			std::filesystem::create_directories(to / relative(*walk));
		else if (walk->is_regular_file(error))
			files.push_back(*walk);
	}
	in_parallel(files.size(), [&](size_t index) {
		const auto &file = files[index];
		const auto name = relative(file);
		const auto target = to / name;
		std::error_code error;
		const auto size = file.file_size(error);
		const auto modified = file.last_write_time(error);
		if (!previous.empty()) {
			// Unchanged since the previous snapshot: both snapshots share the one copy, which neither ever changes.
			const auto prior = previous / name;
			std::error_code missing;
			if (std::filesystem::is_regular_file(prior, missing) && std::filesystem::file_size(prior, missing) == size &&
				std::filesystem::last_write_time(prior, missing) == modified && !missing) {
				std::filesystem::create_hard_link(prior, target, error);
				if (!error)
					return;
			}
		}
		std::filesystem::copy_file(file.path(), target, std::filesystem::copy_options::overwrite_existing);
		std::filesystem::last_write_time(target, modified);
	});
}

std::string timestamp()
{
	const std::time_t now = std::time(nullptr);
	std::tm parts{};
	localtime_r(&now, &parts);
	char text[32];
	std::strftime(text, sizeof(text), "%Y%m%d-%H%M%S", &parts);
	return text;
}

}

std::filesystem::path snapshot_directory(const std::filesystem::path &prefix)
{
	const auto plain = prefix.lexically_normal();
	const auto name = plain.has_filename() ? plain.filename() : plain.parent_path().filename();
	const auto parent = plain.has_filename() ? plain.parent_path() : plain.parent_path().parent_path();
	return parent / (name.string() + ".snapshots");
}

std::vector<std::filesystem::path> list_snapshots(const std::filesystem::path &prefix)
{
	std::vector<std::filesystem::path> found;
	std::error_code error;
	for (const auto &entry : std::filesystem::directory_iterator(snapshot_directory(prefix), error))
		if (entry.is_directory(error) && entry.path().extension() != ".partial")
			found.push_back(entry.path());
	std::sort(found.begin(), found.end());
	return found;
}

BegunSnapshot begin_snapshot(const std::filesystem::path &prefix, std::string_view label)
{
	const auto store = snapshot_directory(prefix);
	std::filesystem::create_directories(store);
	const auto existing = list_snapshots(prefix);
	std::string name = timestamp() + "-";
	for (const char character : label)
		name.push_back(std::isalnum(static_cast<unsigned char>(character)) || character == '-' || character == '.' ? character : '_');
	// Two snapshots in the same second keep apart.
	const std::string first = name;
	for (int count = 2; std::filesystem::exists(store / name); ++count)
		name = first + "~" + std::to_string(count);
	BegunSnapshot begun{prefix, existing.empty() ? std::filesystem::path() : existing.back(), store / (name + ".partial"), store / name};
	std::filesystem::remove_all(begun.partial);
	copy_tree(prefix, begun.partial, begun.previous, Part::files);
	return begun;
}

std::filesystem::path finish_snapshot(const BegunSnapshot &begun)
{
	copy_tree(begun.prefix, begun.partial, begun.previous, Part::folders);
	std::filesystem::rename(begun.partial, begun.place);
	return begun.place;
}

std::filesystem::path take_snapshot(const std::filesystem::path &prefix, std::string_view label)
{
	return finish_snapshot(begin_snapshot(prefix, label));
}

std::filesystem::path restore_snapshot(const std::filesystem::path &prefix, std::optional<std::string> name)
{
	const auto snapshots = list_snapshots(prefix);
	std::filesystem::path chosen;
	if (name) {
		chosen = snapshot_directory(prefix) / *name;
		if (!std::filesystem::is_directory(chosen))
			throw std::runtime_error("no snapshot named " + *name);
	} else {
		if (snapshots.empty())
			throw std::runtime_error("the prefix has no snapshot");
		chosen = snapshots.back();
	}
	const auto kept = take_snapshot(prefix, "before-restore");
	std::error_code error;
	for (const auto &entry : std::filesystem::directory_iterator(prefix, error))
		std::filesystem::remove_all(entry.path());
	copy_tree(chosen, prefix, {});
	return kept;
}

void prune_snapshots(const std::filesystem::path &prefix, std::string_view marker, size_t keep)
{
	std::vector<std::filesystem::path> marked;
	for (const auto &snapshot : list_snapshots(prefix))
		if (snapshot.filename().string().find(marker) != std::string::npos)
			marked.push_back(snapshot);
	for (size_t index = 0; index + keep < marked.size(); ++index)
		std::filesystem::remove_all(marked[index]);
}

}
