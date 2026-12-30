#include "kernel_context.h"
#include "sandbox.h"
#include "text.h"
#include "tray.h"

#include <cctype>
#include <poll.h>

namespace raven {

// The program's file name, without .exe: what the desktop shows its icons and notifications under.
std::string program_name(const KernelContext &context)
{
	auto program = to_utf8(context.launch.image_path.substr(context.launch.image_path.find_last_of(u'\\') + 1));
	auto suffix = program.substr(program.size() < 4 ? 0 : program.size() - 4);
	for (auto &character : suffix)
		character = char(std::tolower(static_cast<unsigned char>(character)));
	if (program.size() > 4 && suffix == ".exe")
		program.resize(program.size() - 4);
	return program;
}

namespace {

// Where the fields of NOTIFYICONDATA are. Its versions grew at the end: the first has a tip of 64 characters and nothing after it, and
// the last two add a GUID and the icon of the balloon.
struct Layout {
	uint64_t window, id, flags, callback, icon, tip, state, mask, info, version, title, guid;

	Layout(bool wide, uint64_t unit) :
		window(wide ? 8 : 4), id(wide ? 16 : 8), flags(id + 4), callback(id + 8), icon(wide ? 32 : 20), tip(wide ? 40 : 24), state(tip + 128 * unit),
		mask(state + 4), info(mask + 4), version(info + 256 * unit), title(version + 4), guid(title + 64 * unit + 4)
	{
	}
};

}

}
