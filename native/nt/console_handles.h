#pragma once

#include "console.h"
#include "file_objects.h"
#include "kernel_context.h"

#include <optional>
#include <string>
#include <string_view>

namespace raven {

struct ConsoleHandle {
	int descriptor;
	bool input;
};

// The terminal behind a handle and whether it is the console's input or a screen buffer; nullopt for anything that is no console.
std::optional<ConsoleHandle> console_handle(KernelContext &context, ApiCall &call, uint64_t handle);
// The console behind the call's first argument, its input or a screen buffer as asked; the call fails with ERROR_INVALID_HANDLE when it
// is anything else.
std::optional<ConsoleHandle> console_end(KernelContext &context, ApiCall &call, bool input);
// Text in a console's code page.
std::u16string console_text(std::string_view bytes, uint32_t page);
std::string console_bytes(std::u16string_view text, uint32_t page);

// A handle to a screen buffer the program made. The last one closed takes the buffer with it.
class ScreenBufferObject : public FileObject {
public:
	ScreenBufferObject(int descriptor, uint32_t access) : FileObject(descriptor, access, false, "/dev/tty", u"CONOUT$", 0) {}
	~ScreenBufferObject() override { TerminalConsole::instance().close_screen(descriptor); }
};

// Screen buffers read and written cell by cell, and the ones a program makes (console_screen_api.cpp).
void register_console_screen_api(ApiRegistry &registry, KernelContext &context);
// Having a console at all, its window, font and aliases (console_session_api.cpp).
void register_console_session_api(ApiRegistry &registry, KernelContext &context);

}
