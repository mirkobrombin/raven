#pragma once

#include <cstdint>
#include <string>
#include <utility>

struct DBusConnection;
struct DBusMessage;

namespace raven {
// As much room as libdbus's iterator takes, whose fields are its own business.
struct alignas(16) BusPosition {
	unsigned char room[160];
};

// The functions of libdbus the tray uses, taken from the library when it is there: no desktop is without it, and the runtime starts
// without it. Where libdbus takes a DBusError it is given none.
struct BusLibrary {
	DBusConnection *(*connect)(int bus, void *error);
	void (*set_exit)(DBusConnection *, uint32_t on);
	int (*request_name)(DBusConnection *, const char *name, unsigned flags, void *error);
	void (*add_match)(DBusConnection *, const char *rule, void *error);
	uint32_t (*descriptor)(DBusConnection *, int *result);
	uint32_t (*read_write)(DBusConnection *, int milliseconds);
	DBusMessage *(*pop)(DBusConnection *);
	uint32_t (*send)(DBusConnection *, DBusMessage *, uint32_t *serial);
	void (*flush)(DBusConnection *);
	void (*close)(DBusConnection *);
	void (*release)(DBusConnection *);
	DBusMessage *(*new_call)(const char *service, const char *path, const char *interface, const char *method);
	DBusMessage *(*new_signal)(const char *path, const char *interface, const char *name);
	DBusMessage *(*new_reply)(DBusMessage *);
	DBusMessage *(*new_error)(DBusMessage *, const char *name, const char *text);
	void (*drop)(DBusMessage *);
	int (*type)(DBusMessage *);
	const char *(*interface)(DBusMessage *);
	const char *(*member)(DBusMessage *);
	uint32_t (*read)(DBusMessage *, BusPosition *);
	void (*write)(DBusMessage *, BusPosition *);
	int (*kind)(BusPosition *);
	void (*get)(BusPosition *, void *value);
	uint32_t (*next)(BusPosition *);
	void (*enter)(BusPosition *, BusPosition *inner);
	uint32_t (*append)(BusPosition *, int kind, const void *value);
	uint32_t (*append_array)(BusPosition *, int kind, const void *values, int count);
	uint32_t (*open)(BusPosition *, int kind, const char *signature, BusPosition *inner);
	uint32_t (*shut)(BusPosition *, BusPosition *inner);

	// Null when the library is not there.
	static const BusLibrary *load();
};

// Writes the values of a message one after the other.
class BusWriter {
public:
	BusWriter(const BusLibrary &bus, DBusMessage *message) : bus(bus) { bus.write(message, &position); }

	void number(int32_t value) { bus.append(&position, 'i', &value); }
	void natural(uint32_t value) { bus.append(&position, 'u', &value); }
	void boolean(bool value)
	{
		const uint32_t wide = value;
		bus.append(&position, 'b', &wide);
	}
	void text(const std::string &value) { written('s', value); }
	void object(const std::string &value) { written('o', value); }
	void bytes(const uint8_t *values, size_t count) { bus.append_array(&position, 'y', &values, int(count)); }

	// Has `fill` write what an array ('a'), a structure ('r'), a dictionary entry ('e') or a variant ('v') holds.
	template <typename Fill> void inside(int kind, const char *signature, Fill fill)
	{
		BusWriter inner(bus);
		bus.open(&position, kind, signature, &inner.position);
		fill(inner);
		bus.shut(&position, &inner.position);
	}
	template <typename Fill> void entry(const char *name, const char *signature, Fill fill)
	{
		inside('e', nullptr, [&](BusWriter &pair) {
			pair.text(name);
			pair.inside('v', signature, fill);
		});
	}

private:
	explicit BusWriter(const BusLibrary &bus) : bus(bus) {}
	void written(int kind, const std::string &value)
	{
		const char *const at = value.c_str();
		bus.append(&position, kind, &at);
	}

	const BusLibrary &bus;
	BusPosition position{};
};

// UTF-8 as the bus takes it: whatever is not is left out, and so are control characters.
std::string bus_text(const std::string &text);

}
