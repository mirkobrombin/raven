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

std::u16string fixed_text(ApiCall &call, uint64_t address, size_t count, bool wide)
{
	std::string narrow;
	std::u16string result;
	for (size_t index = 0; index < count; ++index) {
		const uint16_t character = wide ? call.load<uint16_t>(address + index * 2) : call.load<uint8_t>(address + index);
		if (!character)
			break;
		if (wide)
			result.push_back(char16_t(character));
		else
			narrow.push_back(char(character));
	}
	return wide ? result : from_ansi(narrow, 0);
}

enum : uint32_t { nim_add, nim_modify, nim_delete, nim_set_focus, nim_set_version };
enum : uint32_t { nif_message = 1, nif_icon = 2, nif_tip = 4, nif_state = 8, nif_info = 0x10, nif_guid = 0x20 };

}

void register_tray_api(ApiRegistry &registry, KernelContext &context)
{
	context.tray = std::make_shared<TrayIcons>(program_name(context),
		[&context](uint64_t window, uint32_t message, uint64_t wparam, uint64_t lparam) {
			return context.post_window_message && context.post_window_message(window, message, wparam, lparam);
		}, [&context](std::function<bool()> operation, int descriptor) { context.reactor->add(std::move(operation), descriptor, POLLIN); });
	// A balloon (NIF_INFO), which Windows 10 shows as a notification, is shown as one. The fixed arrays of text need not end.
	const auto notify_icon = [&context](ApiCall &call, bool wide_text) {
		const uint32_t message = call.u32(0);
		if (!call[1] || message > nim_set_version) {
			call.ret(0);
			return;
		}
		const uint64_t data = call[1];
		const Layout at(call.pointer_width() == 8, wide_text ? 2 : 1);
		const uint32_t size = call.load<uint32_t>(data), flags = call.load<uint32_t>(data + at.flags);
		const auto pointer = [&](uint64_t offset) { return call.pointer_width() == 8 ? call.load<uint64_t>(data + offset) : call.load<uint32_t>(data + offset); };
		TrayIcons::Name name{pointer(at.window), call.load<uint32_t>(data + at.id), {}};
		if ((flags & nif_guid) && size >= at.guid + 16) {
			name = {};
			for (uint64_t index = 0; index < 16; ++index)
				std::get<2>(name).push_back(char(call.load<uint8_t>(data + at.guid + index)));
		}
		// The window manager's lock comes before the tray's.
		std::optional<IconBitmap> picture;
		if (message <= nim_modify && (flags & nif_icon) && context.icon_picture)
			picture = context.icon_picture(pointer(at.icon), tray_largest_picture);
		auto &tray = *context.tray;
		const auto held = tray.hold();
		auto *const icon = message == nim_add ? tray.add(name) : tray.find(name);
		if (!icon) {
			call.ret(0);
			return;
		}
		if (message == nim_delete) {
			tray.remove(name);
		} else if (message == nim_set_version) {
			icon->version = call.load<uint32_t>(data + at.version);
		} else if (message != nim_set_focus) {
			if (message == nim_add) {
				icon->window = pointer(at.window);
				icon->id = call.load<uint32_t>(data + at.id);
			}
			if (flags & nif_message)
				icon->callback = call.load<uint32_t>(data + at.callback);
			if (flags & nif_icon)
				icon->picture = std::move(picture);
			if (flags & nif_tip)
				icon->tip = to_utf8(fixed_text(call, data + at.tip, size >= at.info ? 128 : 64, wide_text));
			if ((flags & nif_state) && size >= at.info && (call.load<uint32_t>(data + at.mask) & 1))
				icon->hidden = call.load<uint32_t>(data + at.state) & 1;
			tray.update(*icon);
			if ((flags & nif_info) && size >= at.guid) {
				const auto body = fixed_text(call, data + at.info, 256, wide_text), heading = fixed_text(call, data + at.title, 64, wide_text);
				if (!body.empty())
					sandbox().notify(program_name(context), to_utf8(heading), to_utf8(body));
			}
		}
		call.ret(1);
	};
	registry.add("Shell_NotifyIconW", 2, [notify_icon](ApiCall &call) { notify_icon(call, true); });
	registry.add("Shell_NotifyIconA", 2, [notify_icon](ApiCall &call) { notify_icon(call, false); });
	// Where an icon of the notification area is on the screen. No desktop tells where it shows it, as Windows has no place for one it does
	// not know.
	registry.add("Shell_NotifyIconGetRect", 2, [](ApiCall &call) { call.ret(call[0] && call[1] ? 0x80004005U : 0x80070057U); });
}

}
