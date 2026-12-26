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

// What the spooler says of itself, to a handle opened with no name.
std::optional<std::pair<uint32_t, std::vector<uint8_t>>> server_value(const std::u16string &name)
{
	const auto number = [](uint32_t value) {
		std::vector<uint8_t> bytes(4);
		std::memcpy(bytes.data(), &value, 4);
		return std::pair(number_kind, bytes);
	};
	const auto text = [](const std::string &value) {
		const auto wide = from_utf8(value);
		std::vector<uint8_t> bytes((wide.size() + 1) * 2, 0);
		std::memcpy(bytes.data(), wide.data(), wide.size() * 2);
		return std::pair(text_kind, bytes);
	};
	if (equal_fold(name, u"MajorVersion"))
		return number(3);
	if (equal_fold(name, u"MinorVersion") || equal_fold(name, u"BeepEnabled") || equal_fold(name, u"EventLog"))
		return number(0);
	if (equal_fold(name, u"DefaultSpoolDirectory"))
		return text("C:\\windows\\system32\\spool\\PRINTERS");
	if (equal_fold(name, u"Architecture"))
		return text("Windows x64");
	return std::nullopt;
}

// GetPrinterData(printer, value, kind, data, size, needed), and with a key before the value; `at` is where the value is.
void get_value(ApiCall &call, const Values &values, bool wide, size_t at)
{
	const auto name = text_of(call, call[at], wide);
	uint32_t kind = 0;
	std::vector<uint8_t> data;
	if (opened_server(call[0])) {
		const auto found = server_value(name);
		if (!found)
			return call.ret(error_invalid_parameter);
		std::tie(kind, data) = *found;
	} else {
		const auto path = values.path(call, at == 1 ? driver_values : text_of(call, call[1], wide));
		Key key(values.hive);
		if (!path)
			return call.ret(error_invalid_handle);
		if (!key.open(*path) || values.hive.query(*key, name, kind, data))
			return call.ret(error_file_not_found);
	}
	if (!wide && is_text(kind))
		data = narrowed(data);
	if (call[at + 1])
		call.store<uint32_t>(call[at + 1], kind);
	if (call[at + 4])
		call.store<uint32_t>(call[at + 4], uint32_t(data.size()));
	if (call.u32(at + 3) < data.size())
		return call.ret(error_more_data);
	if (call[at + 2])
		call.write(call[at + 2], data);
	call.ret(0);
}

// SetPrinterData(printer, value, kind, data, size), and with a key before the value.
void set_value(ApiCall &call, const Values &values, bool wide, size_t at)
{
	const auto path = values.path(call, at == 1 ? driver_values : text_of(call, call[1], wide));
	const uint32_t kind = call.u32(at + 1), size = call.u32(at + 3);
	Key key(values.hive);
	if (!path)
		return call.ret(opened_server(call[0]) ? error_access_denied : error_invalid_handle);
	if (size && !call[at + 2])
		return call.ret(error_invalid_parameter);
	auto data = size ? call.read(call[at + 2], size) : std::vector<uint8_t>();
	if (!wide && is_text(kind))
		data = widened(data);
	if (!key.make(*path))
		return call.ret(error_access_denied);
	call.ret(values.hive.set(*key, text_of(call, call[at], wide), kind, data));
}

// EnumPrinterData(printer, index, value, size, needed, kind, data, size, needed): without room for either, the longest of each.
void each_value(ApiCall &call, const Values &values, bool wide)
{
	const auto path = values.path(call, driver_values);
	const size_t unit = wide ? 2 : 1;
	Key key(values.hive);
	if (!path)
		return call.ret(error_invalid_handle);
	const bool open = key.open(*path);
	if (!call.u32(3) && !call.u32(7)) {
		NativeRegistry::Info info;
		if (open)
			values.hive.info(*key, info);
		if (call[4])
			call.store<uint32_t>(call[4], uint32_t((info.longest_name + 1) * unit));
		if (call[8])
			call.store<uint32_t>(call[8], info.longest_data);
		return call.ret(0);
	}
	std::u16string name;
	uint32_t kind = 0;
	std::vector<uint8_t> data;
	if (!open || values.hive.enum_value(*key, call.u32(1), name, kind, data))
		return call.ret(error_no_more_items);
	if (!wide && is_text(kind))
		data = narrowed(data);
	const size_t length = (name.size() + 1) * unit;
	if (call[4])
		call.store<uint32_t>(call[4], uint32_t(length));
	if (call[5])
		call.store<uint32_t>(call[5], kind);
	if (call[8])
		call.store<uint32_t>(call[8], uint32_t(data.size()));
	if (call.u32(3) < length || (call[6] && call.u32(7) < data.size()))
		return call.ret(error_more_data);
	if (wide)
		call.put_wide(call[2], name, name.size() + 1);
	else
		call.put_narrow(call[2], to_utf8(name), name.size() + 1);
	if (call[6])
		call.write(call[6], data);
	call.ret(0);
}

// EnumPrinterDataEx(printer, key, values, size, needed, count): PRINTER_ENUM_VALUES, one after the other with their names and data behind them.
void all_values(ApiCall &call, const Values &values, bool wide)
{
	const auto name = text_of(call, call[1], wide);
	const auto path = values.path(call, name);
	Key key(values.hive);
	if (!path)
		return call.ret(error_invalid_handle);
	if (name.empty())
		return call.ret(error_invalid_parameter);
	if (!key.open(*path))
		return call.ret(error_file_not_found);
	SpoolerRecords records(call, wide);
	uint32_t count = 0, kind = 0;
	std::u16string value;
	std::vector<uint8_t> data;
	for (; !values.hive.enum_value(*key, count, value, kind, data); ++count) {
		if (!wide && is_text(kind))
			data = narrowed(data);
		const auto size = uint32_t(data.size());
		records.text(to_utf8(value)).number(uint32_t((value.size() + 1) * (wide ? 2 : 1))).number(kind).block(data).number(size);
		records.end();
	}
	if (call[5])
		call.store<uint32_t>(call[5], count);
	if (!count) {
		if (call[4])
			call.store<uint32_t>(call[4], 0);
		return call.ret(0);
	}
	call.ret(records.store(call[2], call.u32(3), call[4]) ? 0 : error_more_data);
}

// EnumPrinterKey(printer, key, names, size, needed): the names of the keys below, one after the other and an empty one.
void keys_below(ApiCall &call, const Values &values, bool wide)
{
	const auto path = values.path(call, text_of(call, call[1], wide));
	Key key(values.hive);
	if (!path)
		return call.ret(error_invalid_handle);
	if (!key.open(*path) && call[1] && !text_of(call, call[1], wide).empty())
		return call.ret(error_file_not_found);
	std::u16string names, name;
	for (uint32_t index = 0; *key && !values.hive.enum_key(*key, index, name); ++index)
		names += name + u'\0';
	names += u'\0';
	if (names.size() == 1)
		names += u'\0';
	std::vector<uint8_t> bytes(names.size() * 2);
	std::memcpy(bytes.data(), names.data(), bytes.size());
	if (!wide)
		bytes = narrowed(bytes);
	if (call[4])
		call.store<uint32_t>(call[4], uint32_t(bytes.size()));
	if (call.u32(3) < bytes.size())
		return call.ret(error_more_data);
	call.write(call[2], bytes);
	call.ret(0);
}

void register_values(ApiRegistry &registry, const Values &values, bool wide)
{
	const std::string letter = wide ? "W" : "A";
	registry.add("GetPrinterData" + letter, 6, [values, wide](ApiCall &call) { get_value(call, values, wide, 1); });
	registry.add("GetPrinterDataEx" + letter, 7, [values, wide](ApiCall &call) { get_value(call, values, wide, 2); });
	registry.add("SetPrinterData" + letter, 5, [values, wide](ApiCall &call) { set_value(call, values, wide, 1); });
	registry.add("SetPrinterDataEx" + letter, 6, [values, wide](ApiCall &call) { set_value(call, values, wide, 2); });
	registry.add("EnumPrinterData" + letter, 9, [values, wide](ApiCall &call) { each_value(call, values, wide); });
	registry.add("EnumPrinterDataEx" + letter, 6, [values, wide](ApiCall &call) { all_values(call, values, wide); });
	registry.add("EnumPrinterKey" + letter, 5, [values, wide](ApiCall &call) { keys_below(call, values, wide); });
	for (const bool named : {false, true})
		registry.add((named ? "DeletePrinterDataEx" : "DeletePrinterData") + letter, named ? 3 : 2, [values, wide, named](ApiCall &call) {
			const auto path = values.path(call, named ? text_of(call, call[1], wide) : driver_values);
			Key key(values.hive);
			if (!path)
				return call.ret(error_invalid_handle);
			call.ret(key.open(*path) ? values.hive.remove_value(*key, text_of(call, call[named ? 2 : 1], wide)) : error_file_not_found);
		});
	registry.add("DeletePrinterKey" + letter, 2, [values, wide](ApiCall &call) {
		const auto name = text_of(call, call[1], wide);
		const auto path = values.path(call, name);
		if (!path || name.empty())
			return call.ret(path ? error_invalid_parameter : error_invalid_handle);
		call.ret(values.hive.remove_tree(local_machine, *path));
	});
}

/* ---- forms ---- */

// A form in thousandths of a millimetre: its size and the part that takes ink.
struct Form {
	std::string name;
	uint32_t flags;
	std::array<uint32_t, 6> places;
};

class Forms {
public:
	explicit Forms(NativeRegistry &hive) : hive(hive) {}

	std::vector<Form> own() const
	{
		std::vector<Form> all;
		Key key(hive);
		std::u16string name;
		uint32_t kind = 0;
		std::vector<uint8_t> data;
		if (!key.open(path))
			return all;
		for (uint32_t index = 0; !hive.enum_value(*key, index, name, kind, data); ++index) {
			Form form{to_utf8(name), 0, {}};
			if (kind != binary_kind || data.size() < sizeof form.places)
				continue;
			std::memcpy(form.places.data(), data.data(), sizeof form.places);
			all.push_back(std::move(form));
		}
		return all;
	}
	std::vector<Form> all() const
	{
		constexpr uint32_t built_in = 1;
		std::vector<Form> forms;
		for (const auto &paper : printer_papers()) {
			const uint32_t across = uint32_t(paper.width) * 100, down = uint32_t(paper.height) * 100;
			if (paper.number < first_own_paper)
				forms.push_back({paper.name, built_in, {across, down, 0, 0, across, down}});
		}
		for (auto &form : own())
			forms.push_back(std::move(form));
		return forms;
	}
	std::optional<Form> find(std::u16string_view name) const
	{
		for (auto &form : all())
			if (equal_fold(from_utf8(form.name), name))
				return form;
		return std::nullopt;
	}
	bool keep(const std::u16string &name, const std::array<uint32_t, 6> &places) const
	{
		Key key(hive);
		std::vector<uint8_t> data(sizeof places);
		std::memcpy(data.data(), places.data(), data.size());
		return key.make(path) && !hive.set(*key, name, binary_kind, data);
	}
	bool drop(const std::u16string &name) const
	{
		Key key(hive);
		return key.open(path) && !hive.remove_value(*key, name);
	}

private:
	const std::u16string path = print_path + u"\\Forms";
	NativeRegistry &hive;
};

void add_form(SpoolerRecords &records, const Form &form)
{
	records.number(form.flags).text(form.name);
	for (const uint32_t place : form.places)
		records.number(place);
	records.end();
}

// AddForm(printer, level, form) and SetForm(printer, name, level, form): the size and the ink of FORM_INFO_1 at `at`.
std::array<uint32_t, 6> places_at(ApiCall &call, uint64_t at)
{
	std::array<uint32_t, 6> places;
	const size_t width = call.pointer_width();
	for (size_t index = 0; index < places.size(); ++index)
		places[index] = call.load<uint32_t>(at + width * 2 + index * 4);
	return places;
}

bool fits(const std::array<uint32_t, 6> &places)
{
	const auto &[across, down, left, top, right, bottom] = places;
	return int32_t(across) > 0 && int32_t(down) > 0 && left < right && top < bottom && right <= across && bottom <= down;
}

bool known(ApiCall &call)
{
	if (opened_printer(call[0]) || opened_server(call[0]))
		return true;
	call.fail(error_invalid_handle);
	return false;
}

void register_forms(ApiRegistry &registry, const std::shared_ptr<Forms> &forms, bool wide)
{
	const std::string letter = wide ? "W" : "A";
	// EnumForms(printer, level, buffer, size, needed, count) and GetForm(printer, name, level, buffer, size, needed).
	registry.add("EnumForms" + letter, 6, [forms, wide](ApiCall &call) {
		if (!known(call))
			return;
		list(call, wide, 1, [&](SpoolerRecords &records, uint32_t level) {
			const auto all = level == 1 ? forms->all() : std::vector<Form>();
			for (const auto &form : all)
				add_form(records, form);
			return uint32_t(all.size());
		});
	});
	registry.add("GetForm" + letter, 6, [forms, wide](ApiCall &call) {
		if (!known(call))
			return;
		const auto form = forms->find(text_of(call, call[1], wide));
		if (!form || call.u32(2) != 1) {
			call.fail(form ? error_invalid_level : error_invalid_form);
			return;
		}
		SpoolerRecords records(call, wide);
		add_form(records, *form);
		records.store(call[3], call.u32(4), call[5]);
	});
	registry.add("AddForm" + letter, 3, [forms, wide](ApiCall &call) {
		if (!known(call))
			return;
		const auto name = call[2] ? text_of(call, call.load_pointer(call[2] + call.pointer_width()), wide) : std::u16string();
		if (call.u32(1) != 1 || name.empty()) {
			call.fail(call.u32(1) != 1 ? error_invalid_level : error_invalid_form);
			return;
		}
		const auto places = places_at(call, call[2]);
		if (forms->find(name))
			call.fail(error_file_exists);
		else if (!fits(places))
			call.fail(error_invalid_parameter);
		else if (forms->keep(name, places))
			call.ret(1);
		else
			call.fail(error_access_denied);
	});
	registry.add("SetForm" + letter, 4, [forms, wide](ApiCall &call) {
		if (!known(call))
			return;
		const auto name = text_of(call, call[1], wide);
		const auto form = forms->find(name);
		if (!form || form->flags || !call[3] || !fits(places_at(call, call[3])))
			call.fail(!form ? error_invalid_form : error_invalid_parameter);
		else if (forms->keep(from_utf8(form->name), places_at(call, call[3])))
			call.ret(1);
		else
			call.fail(error_access_denied);
	});
	registry.add("DeleteForm" + letter, 2, [forms, wide](ApiCall &call) {
		if (!known(call))
			return;
		const auto form = forms->find(text_of(call, call[1], wide));
		if (form && form->flags)
			call.fail(error_invalid_parameter);
		else if (form && forms->drop(from_utf8(form->name)))
			call.ret(1);
		else
			call.fail(error_invalid_form);
	});
}

void register_lists(ApiRegistry &registry, bool wide)
{
	const std::string letter = wide ? "W" : "A";
	registry.add("EnumPorts" + letter, 6, [wide](ApiCall &call) { list(call, wide, 1, ports); });
	registry.add("EnumMonitors" + letter, 6, [wide](ApiCall &call) {
		list(call, wide, 1, [&](SpoolerRecords &records, uint32_t level) {
			if (!level || level > 2)
				return 0u;
			records.text(monitor_name);
			if (level == 2)
				records.text("Windows x64").text("localspl.dll");
			records.end();
			return 1u;
		});
	});
	registry.add("EnumPrintProcessors" + letter, 7, [wide](ApiCall &call) {
		if (!environment_of(call, call[1], wide)) {
			call.fail(error_invalid_environment);
			return;
		}
		list(call, wide, 2, [](SpoolerRecords &records, uint32_t level) {
			if (level != 1)
				return 0u;
			records.text(processor_name);
			records.end();
			return 1u;
		});
	});
	registry.add("EnumPrintProcessorDatatypes" + letter, 7, [wide](ApiCall &call) {
		static const std::array names{"RAW", "RAW [FF appended]", "RAW [FF auto]", "NT EMF 1.003", "NT EMF 1.006", "NT EMF 1.007", "NT EMF 1.008", "TEXT", "XPS2GDI"};
		if (!equal_fold(text_of(call, call[1], wide), from_utf8(processor_name))) {
			call.fail(error_unknown_processor);
			return;
		}
		list(call, wide, 2, [](SpoolerRecords &records, uint32_t level) {
			if (level != 1)
				return 0u;
			for (const auto *name : names) {
				records.text(name);
				records.end();
			}
			return uint32_t(names.size());
		});
	});
	registry.add("EnumPrinterDrivers" + letter, 7, [wide](ApiCall &call) {
		const auto environment = environment_of(call, call[1], wide);
		if (!environment) {
			call.fail(error_invalid_environment);
			return;
		}
		list(call, wide, 2, [&](SpoolerRecords &records, uint32_t level) { return drivers(records, level, *environment); });
	});
	registry.add("GetPrinterDriverDirectory" + letter, 6, [wide](ApiCall &call) { folder(call, wide, "C:\\windows\\system32\\spool\\DRIVERS\\"); });
	registry.add("GetPrintProcessorDirectory" + letter, 6, [wide](ApiCall &call) { folder(call, wide, "C:\\windows\\system32\\spool\\PRTPROCS\\"); });
}

// Printers are the prefix's to set up: no program adds a driver, a port or a monitor, and none it asks to remove is there.
void register_setup(ApiRegistry &registry, bool wide)
{
	const std::string letter = wide ? "W" : "A";
	const auto refuse = [&](const std::string &name, uint32_t words, uint32_t error) {
		registry.add(name + letter, words, [error](ApiCall &call) { call.fail(error); });
	};
	registry.add("AddMonitor" + letter, 3, [](ApiCall &call) { call.fail(call.u32(1) == 2 ? error_access_denied : error_invalid_level); });
	refuse("DeleteMonitor", 3, error_unknown_monitor);
	refuse("AddPort", 3, error_not_supported);
	refuse("AddPortEx", 4, error_invalid_parameter);
	refuse("ConfigurePort", 3, error_unknown_port);
	refuse("DeletePort", 3, error_unknown_port);
	refuse("AddPrintProcessor", 4, error_access_denied);
	refuse("DeletePrintProcessor", 3, error_unknown_processor);
	refuse("AddPrintProvidor", 3, error_access_denied);
	refuse("DeletePrintProvidor", 3, error_invalid_parameter);
	refuse("AddPrinterDriver", 3, error_access_denied);
	refuse("AddPrinterDriverEx", 4, error_access_denied);
	refuse("DeletePrinterDriver", 3, error_unknown_driver);
	refuse("DeletePrinterDriverEx", 5, error_unknown_driver);
	// Printers of other machines are the host's to connect.
	refuse("AddPrinterConnection", 1, error_invalid_printer_name);
	refuse("AddPrinterConnection2", 4, error_invalid_printer_name);
	refuse("DeletePrinterConnection", 1, error_invalid_printer_name);
	// These answer an HRESULT.
	constexpr uint32_t denied = 0x80070005;
	registry.add("UploadPrinterDriverPackage" + letter, 7, [](ApiCall &call) { call.ret(denied); });
	registry.add("InstallPrinterDriverFromPackage" + letter, 5, [](ApiCall &call) { call.ret(denied); });
}

}

void register_spooler_lists(ApiRegistry &registry, NativeRegistry &hive)
{
	const auto forms = std::make_shared<Forms>(hive);
	set_own_papers([forms] {
		std::vector<Paper> papers;
		for (auto &form : forms->own())
			papers.push_back({int16_t(first_own_paper + papers.size()), form.name, int32_t(form.places[0] / 100), int32_t(form.places[1] / 100)});
		return papers;
	});
	for (const bool wide : {true, false}) {
		register_lists(registry, wide);
		register_values(registry, {hive}, wide);
		register_forms(registry, forms, wide);
		register_setup(registry, wide);
	}
}

}
