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
