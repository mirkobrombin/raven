#include "api.h"
#include "printer.h"
#include "spooler_records.h"
#include "nt/registry.h"

#include <algorithm>
#include <array>

// What winspool lists beside the printers: ports, monitors, print processors and drivers; the values programs keep with a printer; and forms.

namespace raven {

namespace {

using namespace spooler;

constexpr uint32_t error_file_not_found = 2, error_access_denied = 5, error_invalid_handle = 6, error_invalid_parameter = 87, error_more_data = 234,
	error_no_more_items = 259, error_unknown_port = 1796, error_unknown_driver = 1797, error_unknown_processor = 1798, error_unknown_monitor = 3000,
	error_invalid_level = 124, error_invalid_printer_name = 1801, error_invalid_environment = 1805, error_file_exists = 80, error_invalid_form = 1902, error_not_supported = 50;
constexpr uint32_t text_kind = 1, expanded_kind = 2, binary_kind = 3, number_kind = 4, texts_kind = 7;
constexpr uint64_t local_machine = 0x80000002;
const std::u16string print_path = u"SYSTEM\\CurrentControlSet\\Control\\Print";
const std::u16string driver_values = u"PrinterDriverData";

// A registry key that closes by itself.
class Key {
public:
	explicit Key(NativeRegistry &hive) : hive(hive) {}
	~Key()
	{
		if (key)
			hive.close(key);
	}
	Key(const Key &) = delete;
	Key &operator=(const Key &) = delete;
	bool open(const std::u16string &path) { return !hive.open(local_machine, path, key); }
	bool make(const std::u16string &path)
	{
		uint32_t disposition;
		return !hive.create(local_machine, path, key, disposition);
	}
	uint64_t operator*() const { return key; }

private:
	NativeRegistry &hive;
	uint64_t key = 0;
};

/* ---- lists ---- */

using Fill = std::function<uint32_t(SpoolerRecords &, uint32_t level)>;

// The calls that list something end alike: level, buffer, size, needed and count, from the argument `at` on. The filler answers how many
// records it made, none for a level it does not know.
void list(ApiCall &call, bool wide, size_t at, const Fill &fill)
{
	SpoolerRecords records(call, wide);
	const uint32_t count = fill(records, call.u32(at));
	if (!count) {
		call.fail(error_invalid_level);
		return;
	}
	if (call[at + 4])
		call.store<uint32_t>(call[at + 4], 0);
	if (records.store(call[at + 1], call.u32(at + 2), call[at + 3]) && call[at + 4])
		call.store<uint32_t>(call[at + 4], count);
}

uint32_t ports(SpoolerRecords &records, uint32_t level)
{
	constexpr uint32_t both_ways = 3;
	static const std::array names{"COM1:", "COM2:", "FILE:", "LPT1:", "LPT2:", port_name};
	if (!level || level > 2)
		return 0;
	for (const auto *name : names) {
		records.text(name);
		if (level == 2)
			records.text("Local Monitor").text(monitor_name).number(both_ways).number(0);
		records.end();
	}
	return uint32_t(names.size());
}

// "Windows x64" and its folder, by the name a program gives; for no name that of the spooler, whatever the width of the program.
struct Environment {
	const char *name, *folder;
};

std::optional<Environment> environment_of(ApiCall &call, uint64_t address, bool wide)
{
	static constexpr std::array all{Environment{"Windows x64", "x64"}, Environment{"Windows NT x86", "w32x86"}, Environment{"Windows 4.0", "win40"}};
	const auto wanted = text_of(call, address, wide);
	if (wanted.empty())
		return all[0];
	for (const auto &one : all)
		if (equal_fold(from_utf8(one.name), wanted))
			return one;
	return std::nullopt;
}

uint32_t drivers(SpoolerRecords &records, uint32_t level, const Environment &environment)
{
	const std::string folder = std::string("C:\\windows\\system32\\spool\\drivers\\") + environment.folder + "\\3\\";
	if (!level || level > 3)
		return 0;
	if (level > 1)
		records.number(3);
	records.text(driver_name);
	if (level > 1)
		records.text(environment.name).text(folder + "ravenpdf.dll").text(folder + "ravenpdf.ppd").text(folder + "ravenui.dll");
	if (level > 2)
		records.text("").pointer(0).text("").text("RAW");
	records.end();
	return 1;
}

// GetPrinterDriverDirectory and GetPrintProcessorDirectory(server, environment, level, buffer, size, needed): the folder alone.
void folder(ApiCall &call, bool wide, const std::string &before)
{
	const auto environment = environment_of(call, call[1], wide);
	if (!environment) {
		call.fail(error_invalid_environment);
		return;
	}
	const auto text = from_utf8(before + environment->folder);
	const size_t needed = (text.size() + 1) * (wide ? 2 : 1);
	// The narrow form tells the size of the wide one, too.
	if (call[5])
		call.store<uint32_t>(call[5], uint32_t((text.size() + 1) * 2));
	if (!call[3] || call.u32(4) < needed) {
		call.fail(122);  // ERROR_INSUFFICIENT_BUFFER
		return;
	}
	if (wide)
		call.put_wide(call[3], text, text.size() + 1);
	else
		call.put_narrow(call[3], to_utf8(text), text.size() + 1);
	call.ret(1);
}

/* ---- the values of a printer ---- */

struct Values {
	NativeRegistry &hive;
	// Where the values of the printer behind a handle are; nothing for a handle that is none.
	std::optional<std::u16string> path(ApiCall &call, const std::u16string &key) const
	{
		const auto printer = opened_printer(call[0]);
		if (!printer)
			return std::nullopt;
		const auto whole = print_path + u"\\Printers\\" + from_utf8(printer->name);
		return key.empty() ? whole : whole + u"\\" + key;
	}
};

bool is_text(uint32_t kind) { return kind == text_kind || kind == expanded_kind || kind == texts_kind; }

std::vector<uint8_t> narrowed(const std::vector<uint8_t> &data)
{
	std::u16string text(data.size() / 2, u'\0');
	std::memcpy(text.data(), data.data(), text.size() * 2);
	const auto bytes = to_ansi(text, system_ansi_page());
	return {bytes.begin(), bytes.end()};
}

std::vector<uint8_t> widened(const std::vector<uint8_t> &data)
{
	const auto text = from_ansi({reinterpret_cast<const char *>(data.data()), data.size()}, system_ansi_page());
	std::vector<uint8_t> bytes(text.size() * 2);
	std::memcpy(bytes.data(), text.data(), bytes.size());
	return bytes;
}
