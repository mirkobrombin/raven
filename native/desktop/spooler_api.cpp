#include "api.h"
#include "printer.h"
#include "nt/text.h"

#include <algorithm>
#include <cstring>

// What winspool says of the printers a prefix has: their settings, their papers, their driver and their forms.

namespace raven {

namespace {

constexpr uint32_t error_access_denied = 5, error_invalid_handle = 6, error_invalid_parameter = 87, error_not_implemented = 120,
	error_insufficient_buffer = 122, error_invalid_printer = 1801, error_invalid_level = 1804, error_invalid_form = 1902;
constexpr uint64_t failed_capability = UINT32_MAX;
const char *const driver_name = "Raven PDF", *const port_name = "USB001:", *const processor_name = "winprint";

// Records a call fills in the caller's buffer, their fields in order: words, numbers as wide as a pointer, and strings and blocks, which lie
// behind the last record with their address in its field.
class Records {
public:
	Records(ApiCall &call, bool wide) : call(call), wide(wide), width(call.pointer_width()) {}

	Records &number(uint32_t value)
	{
		fields.push_back({4, value, {}});
		return *this;
	}
	Records &pointer(uint64_t value)
	{
		fields.push_back({width, value, {}});
		return *this;
	}
	Records &text(const std::string &value)
	{
		std::vector<uint8_t> bytes;
		if (wide) {
			const auto text = from_utf8(value);
			bytes.resize((text.size() + 1) * 2, 0);
			std::memcpy(bytes.data(), text.data(), text.size() * 2);
		} else {
			const auto text = to_ansi(from_utf8(value), 1252);
			bytes.assign(text.begin(), text.end());
			bytes.push_back(0);
		}
		return block(std::move(bytes));
	}
	Records &block(std::vector<uint8_t> bytes)
	{
		fields.push_back({width, 0, std::move(bytes)});
		return *this;
	}
	// A record ends: the next one starts where a pointer may.
	void end() { fields.push_back({0, 0, {}}); }

	// Writes them, or says how much room they need: `size` is the buffer's, and `needed` where the size they take goes.
	bool store(uint64_t buffer, uint32_t size, uint64_t needed)
	{
		const auto aligned = [this](size_t at, size_t to) { return (at + to - 1) / to * to; };
		size_t records = 0;
		for (const auto &field : fields)
			records = field.size ? aligned(records, field.size) + field.size : aligned(records, width);
		std::vector<uint8_t> bytes(records, 0);
		size_t at = 0;
		for (const auto &field : fields) {
			if (!field.size) {
				at = aligned(at, width);
				continue;
			}
			at = aligned(at, field.size);
			uint64_t value = field.value;
			if (!field.bytes.empty()) {
				bytes.resize(aligned(bytes.size(), width), 0);
				value = buffer + bytes.size();
				bytes.insert(bytes.end(), field.bytes.begin(), field.bytes.end());
			}
			std::memcpy(bytes.data() + at, &value, field.size);
			at += field.size;
		}
		if (needed)
			call.store<uint32_t>(needed, uint32_t(bytes.size()));
		if (!buffer || size < bytes.size()) {
			call.fail(error_insufficient_buffer);
			return false;
		}
		call.write(buffer, bytes);
		call.ret(1);
		return true;
	}

private:
	struct Field {
		size_t size;
		uint64_t value;
		std::vector<uint8_t> bytes;
	};
	ApiCall &call;
	const bool wide;
	const size_t width;
	std::vector<Field> fields;
};

std::u16string text_of(ApiCall &call, uint64_t address, bool wide)
{
	return !address ? std::u16string() : wide ? call.wide(address) : from_ansi(call.narrow(address), 1252);
}

std::optional<PrinterSettings> settings_of(ApiCall &call, uint64_t address, bool wide)
{
	PrinterSettings settings;
	if (!address)
		return settings;
	const size_t size = call.load<uint16_t>(address + (wide ? 68 : 36));
	if (!settings.merge(call.read(address, std::min<size_t>(size, wide ? PrinterSettings::wide_size : PrinterSettings::narrow_size)), wide))
		return std::nullopt;
	return settings;
}

std::optional<Sandbox::Printer> printer_of(ApiCall &call)
{
	auto printer = opened_printer(call[0]);
	if (!printer)
		call.fail(error_invalid_handle);
	return printer;
}

// DocumentProperties(window, printer, name, output, input, mode): the size of a DEVMODE, or one with the printer's settings and what the
// input changes of them. A program that asks for the dialogue gets the settings as they are.
void document_properties(ApiCall &call, bool wide)
{
	constexpr uint32_t mode_copy = 2, mode_modify = 8;
	const auto printer = opened_printer(call[1]) ? opened_printer(call[1]) : find_printer(text_of(call, call[2], wide));
	const uint32_t mode = call.u32(5);
	if (!printer) {
		call.fail(error_invalid_printer, UINT32_MAX);
		return;
	}
	if (!mode) {
		call.ret(wide ? PrinterSettings::wide_size : PrinterSettings::narrow_size);
		return;
	}
	const auto settings = settings_of(call, mode & mode_modify ? call[4] : 0, wide);
	if (!settings) {
		call.fail(error_invalid_parameter, UINT32_MAX);
		return;
	}
	if ((mode & mode_copy) && call[3])
		call.write(call[3], settings->mode(printer->name, wide));
	call.ret(1);
}
