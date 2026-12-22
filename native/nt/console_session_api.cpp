#include "console_handles.h"

#include <cstring>
#include <memory>
#include <vector>

// Whether the process has a console, and the things a console has besides text: a window, a font, a mouse, aliases, and an input that
// programs can write to.

namespace raven {

namespace {

constexpr uint32_t error_access_denied = 5, error_invalid_handle = 6, error_invalid_parameter = 87, error_gen_failure = 31;
// The cells of the font a console is taken to draw with.
constexpr int16_t font_width = 8, font_height = 16;

// Gives the program handles to the console where it has no standard handles, as a windowed program has none.
void fill_standard_handles(KernelContext &context, ApiCall &call)
{
	const size_t width = call.pointer_width();
	const uint64_t parameters = call.load_pointer(call.environment.peb() + (width == 4 ? 0x10 : 0x20));
	const uint64_t none = width == 4 ? UINT32_MAX : UINT64_MAX;
	for (uint32_t index = 0; index < 3 && parameters; ++index) {
		const uint64_t held = call.load_pointer(parameters + (width == 4 ? 0x18 : 0x20) + index * width);
		if (held && held != none)
			continue;
		const int descriptor = open_console_terminal();
		if (descriptor < 0)
			return;
		const auto made = context.objects.add_object(std::make_shared<FileObject>(descriptor, 0xc0000000U, false, "/dev/tty",
			index ? u"CONOUT$" : u"CONIN$", 0));
		if (!made.status)
			call.environment.set_standard_handle(uint32_t(-10) - index, made.value);
	}
}

// INPUT_RECORDs as the console keeps them.
std::vector<ConsoleKey> events_of(const std::vector<uint8_t> &records, bool wide, uint32_t page)
{
	std::vector<ConsoleKey> events;
	for (size_t at = 0; at + 20 <= records.size(); at += 20) {
		const uint8_t *record = records.data() + at;
		ConsoleKey event;
		std::memcpy(&event.event, record, 2);
		if (event.event == 1) {
			uint32_t down;
			std::memcpy(&down, record + 4, 4);
			event.down = down;
			std::memcpy(&event.repeat, record + 8, 2);
			std::memcpy(&event.key, record + 10, 2);
			std::memcpy(&event.scan, record + 12, 2);
			std::memcpy(&event.character, record + 14, 2);
			std::memcpy(&event.controls, record + 16, 4);
			if (!wide && event.character) {
				const char narrow = char(event.character);
				const auto text = console_text(std::string_view(&narrow, 1), page);
				event.character = text.empty() ? u'?' : text[0];
			}
		} else if (event.event == 4) {
			std::memcpy(&event.key, record + 4, 2);
			std::memcpy(&event.scan, record + 6, 2);
		} else
			std::memcpy(event.raw.data(), record + 4, event.raw.size());
		events.push_back(event);
	}
	return events;
}

}

static void register_window(ApiRegistry &registry, KernelContext &context)
{
	auto &console = TerminalConsole::instance();
	const auto output_of = [&context](ApiCall &call) { return console_end(context, call, false); };
	// The console has no window of its own: the terminal draws it.
	registry.add("GetConsoleWindow", 0, [](ApiCall &call) { call.ret(0); });
	// SetConsoleWindowInfo(screen, absolute, rectangle): the window always shows the whole screen buffer, so a smaller one is taken as
	// shown and a larger one cannot be.
	registry.add("SetConsoleWindowInfo", 3, [output_of, &console](ApiCall &call) {
		const auto found = output_of(call);
		if (!found)
			return;
		const auto size = console.size(found->descriptor);
		int side[4];
		for (uint32_t at = 0; at < 4; ++at)
			side[at] = call.load<int16_t>(call[2] + at * 2) + (call.u32(1) ? 0 : at == 2 ? size.columns - 1 : at == 3 ? size.rows - 1 : 0);
		if (side[2] < side[0] || side[3] < side[1] || side[0] < 0 || side[1] < 0 || side[2] >= size.columns || side[3] >= size.rows) {
			call.fail(error_invalid_parameter);
			return;
		}
		call.ret(1);
	});
	// The person at the terminal decides its size. A screen buffer smaller than the window is refused, as on Windows.
	registry.add("SetConsoleScreenBufferSize", 2, [output_of, &console](ApiCall &call) {
		const auto found = output_of(call);
		if (!found)
			return;
		const auto size = console.size(found->descriptor);
		if (int16_t(call.u32(1) & 0xffff) < size.columns || int16_t(call.u32(1) >> 16) < size.rows)
			call.fail(error_invalid_parameter);
		else
			call.ret(1);
	});
	registry.add("SetConsoleScreenBufferInfoEx", 2, [output_of, &console](ApiCall &call) {
		const auto found = output_of(call);
		if (!found)
			return;
		if (call.load<uint32_t>(call[1]) != 96) {
			call.fail(error_invalid_parameter);
			return;
		}
		call.ret(console.set_attribute(found->descriptor, call.load<uint16_t>(call[1] + 12)));
	});
	registry.add("GetConsoleDisplayMode", 1, [](ApiCall &call) {
		call.store<uint32_t>(call[0], 0);
		call.ret(1);
	});
	registry.add("SetConsoleDisplayMode", 3, [](ApiCall &call) { call.fail(error_invalid_parameter); });
	registry.add("GetNumberOfConsoleMouseButtons", 1, [](ApiCall &call) {
		call.store<uint32_t>(call[0], 3);
		call.ret(1);
	});
	// CONSOLE_SELECTION_INFO: the terminal keeps its selection to itself.
	registry.add("GetConsoleSelectionInfo", 1, [](ApiCall &call) {
		call.write(call[0], std::vector<uint8_t>(20, 0));
		call.ret(1);
	});
	// CONSOLE_FONT_INFO: the font's number and the size of its cells.
	registry.add("GetCurrentConsoleFont", 3, [output_of](ApiCall &call) {
		if (!output_of(call))
			return;
		call.store<uint32_t>(call[2], 0);
		call.store<int16_t>(call[2] + 4, font_width);
		call.store<int16_t>(call[2] + 6, font_height);
		call.ret(1);
	});
	registry.add("GetCurrentConsoleFontEx", 3, [output_of](ApiCall &call) {
		if (!output_of(call))
			return;
		if (call.load<uint32_t>(call[2]) != 84) {
			call.fail(error_invalid_parameter);
			return;
		}
		call.write(call[2] + 4, std::vector<uint8_t>(80, 0));
		call.store<int16_t>(call[2] + 8, font_width);
		call.store<int16_t>(call[2] + 10, font_height);
		call.store<uint32_t>(call[2] + 12, 0x36);  // FF_MODERN, a TrueType vector font
		call.store<uint32_t>(call[2] + 16, 400);
		call.put_wide(call[2] + 20, u"Consolas", 32);
		call.ret(1);
	});
	// The font is the terminal's.
	registry.add("SetCurrentConsoleFontEx", 3, [output_of](ApiCall &call) {
		if (output_of(call))
			call.ret(1);
	});
	registry.add("GetConsoleFontSize", 2, [output_of](ApiCall &call) {
		if (output_of(call))
			call.ret(uint32_t(font_width) | uint32_t(font_height) << 16);
	});
}
