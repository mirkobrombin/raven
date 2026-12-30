#include "tray_bus.h"

#include <dlfcn.h>
#include <type_traits>

namespace raven {

const BusLibrary *BusLibrary::load()
{
	static const BusLibrary *const loaded = []() -> const BusLibrary * {
		void *const library = ::dlopen("libdbus-1.so.3", RTLD_NOW | RTLD_LOCAL);
		if (!library)
			return nullptr;
		static BusLibrary found;
		bool whole = true;
		const auto take = [&](auto &function, const char *name) {
			function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(::dlsym(library, name));
			whole = whole && function;
		};
		take(found.connect, "dbus_bus_get_private");
		take(found.set_exit, "dbus_connection_set_exit_on_disconnect");
		take(found.request_name, "dbus_bus_request_name");
		take(found.add_match, "dbus_bus_add_match");
		take(found.descriptor, "dbus_connection_get_unix_fd");
		take(found.read_write, "dbus_connection_read_write");
		take(found.pop, "dbus_connection_pop_message");
		take(found.send, "dbus_connection_send");
		take(found.flush, "dbus_connection_flush");
		take(found.close, "dbus_connection_close");
		take(found.release, "dbus_connection_unref");
		take(found.new_call, "dbus_message_new_method_call");
		take(found.new_signal, "dbus_message_new_signal");
		take(found.new_reply, "dbus_message_new_method_return");
		take(found.new_error, "dbus_message_new_error");
		take(found.drop, "dbus_message_unref");
		take(found.type, "dbus_message_get_type");
		take(found.interface, "dbus_message_get_interface");
		take(found.member, "dbus_message_get_member");
		take(found.read, "dbus_message_iter_init");
		take(found.write, "dbus_message_iter_init_append");
		take(found.kind, "dbus_message_iter_get_arg_type");
		take(found.get, "dbus_message_iter_get_basic");
		take(found.next, "dbus_message_iter_next");
		take(found.enter, "dbus_message_iter_recurse");
		take(found.append, "dbus_message_iter_append_basic");
		take(found.append_array, "dbus_message_iter_append_fixed_array");
		take(found.open, "dbus_message_iter_open_container");
		take(found.shut, "dbus_message_iter_close_container");
		return whole ? &found : nullptr;
	}();
	return loaded;
}

std::string bus_text(const std::string &text)
{
	std::string kept;
	for (size_t at = 0; at < text.size();) {
		const auto byte = [&](size_t offset) { return at + offset < text.size() ? static_cast<unsigned char>(text[at + offset]) : 0U; };
		const uint32_t first = byte(0);
		const size_t length = first < 0x80 ? 1 : first >= 0xc2 && first < 0xe0 ? 2 : first >= 0xe0 && first < 0xf0 ? 3 : first >= 0xf0 && first < 0xf5 ? 4 : 0;
		uint32_t character = length == 1 ? first : length ? first & (0x7fU >> length) : 0;
		bool whole = length != 0;
		for (size_t offset = 1; whole && offset < length; ++offset) {
			whole = (byte(offset) & 0xc0) == 0x80;
			character = character << 6 | (byte(offset) & 0x3f);
		}
		// The shortest form alone, no half of a pair, and nothing past the last character there is.
		constexpr uint32_t least[] = {0, 0x20, 0x80, 0x800, 0x10000};
		whole = whole && character >= least[length] && character != 0x7f && !(character >= 0xd800 && character < 0xe000) && character < 0x110000;
		if (whole || first == '\n')
			kept.append(text, at, whole ? length : 1);
		at += whole ? length : 1;
	}
	return kept;
}

}
