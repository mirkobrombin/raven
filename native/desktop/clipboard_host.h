#pragma once

#include "clipboard_store.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace raven {

// The clipboard formats of Windows and the forms, by their MIME names, in which the host's desktop passes the same things on: text, HTML,
// rich text, lists of files and pictures.

// How the paths of a list of files are spelled on either side; an empty one stands for a file the other side cannot reach.
struct ClipboardPaths {
	std::function<std::u16string(const std::filesystem::path &)> guest;
	std::function<std::filesystem::path(std::u16string_view)> host;
};

struct HostClipboard {
	std::vector<std::pair<uint32_t, std::vector<uint8_t>>> formats;
	// The sum of what the host gave, for telling it from another selection.
	uint64_t sum = 0;
};

// The form by which the programs of a prefix know a selection of one of theirs, which they share without the host.
const std::string &raven_form();
std::vector<std::string> host_forms(const ClipboardState &state);
// Of the forms a selection comes in, the ones that are worth asking for: the best of each kind.
std::vector<std::string> wanted_forms(const std::set<std::string> &offered);
HostClipboard from_host_forms(const std::map<std::string, std::string> &forms, const ClipboardPaths &paths);
// The formats a form is made of, best first, and the form made of the bytes of one; empty when they are damaged.
std::vector<uint32_t> formats_of_host_form(std::string_view form);
std::string to_host_form(std::string_view form, uint32_t format, const std::vector<uint8_t> &bytes, const ClipboardPaths &paths);

}
