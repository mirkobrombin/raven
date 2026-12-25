#include "api.h"
#include "printer.h"
#include "spooler_records.h"

#include <algorithm>
#include <cstring>

// What winspool says of the printers a prefix has: their settings, their papers, their driver and their forms.

namespace raven {

namespace {

using namespace spooler;

constexpr uint32_t error_access_denied = 5, error_invalid_handle = 6, error_invalid_data = 13, error_invalid_parameter = 87, error_not_implemented = 120,
	error_invalid_level = 124, error_invalid_printer = 1801, error_no_document = 3003;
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
			const auto text = to_ansi(from_utf8(value), system_ansi_page());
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
	return !address ? std::u16string() : wide ? call.wide(address) : from_ansi(call.narrow(address), system_ansi_page());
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

// DeviceCapabilities(printer, port, capability, output, mode): a number, or with an output as many entries as there are.
void capabilities(ApiCall &call, bool wide)
{
	const auto printer = find_printer(text_of(call, call[0], wide));
	const auto settings = settings_of(call, call[4], wide);
	if (!printer || !settings) {
		call.fail(printer ? error_invalid_parameter : error_invalid_printer, failed_capability);
		return;
	}
	const auto papers = printer_papers();
	const uint64_t output = call[3];
	const auto name_at = [&](size_t index, size_t characters, const std::string &name) {
		if (wide)
			call.put_wide(output + index * characters * 2, from_utf8(name), characters);
		else
			call.put_narrow(output + index * characters, name, characters);
	};
	const auto point = [](int32_t across, int32_t down) { return uint64_t(uint32_t(uint16_t(across)) | uint32_t(uint16_t(down)) << 16); };
	switch (call.u32(2)) {
	case 1: call.ret(0x1b903); return;                                   // DC_FIELDS
	case 2:                                                              // DC_PAPERS
		for (size_t index = 0; output && index < papers.size(); ++index)
			call.store<uint16_t>(output + index * 2, uint16_t(papers[index].number));
		call.ret(papers.size());
		return;
	case 3:                                                              // DC_PAPERSIZE
		for (size_t index = 0; output && index < papers.size(); ++index) {
			call.store<int32_t>(output + index * 8, papers[index].width);
			call.store<int32_t>(output + index * 8 + 4, papers[index].height);
		}
		call.ret(papers.size());
		return;
	case 4: call.ret(point(500, 500)); return;                           // DC_MINEXTENT
	case 5: call.ret(point(2970, 4200)); return;                         // DC_MAXEXTENT
	case 6:                                                              // DC_BINS: DMBIN_AUTO
		if (output)
			call.store<uint16_t>(output, 7);
		call.ret(1);
		return;
	case 7: case 22: call.ret(1); return;                                // DC_DUPLEX, DC_COLLATE
	case 8: call.ret(wide ? PrinterSettings::wide_size : PrinterSettings::narrow_size); return;  // DC_SIZE
	case 9: call.ret(0); return;                                         // DC_EXTRA
	case 10: call.ret(0x0401); return;                                   // DC_VERSION
	case 11: call.ret(1); return;                                        // DC_DRIVER
	case 12:                                                             // DC_BINNAMES
		if (output)
			name_at(0, 24, "Automatic");
		call.ret(1);
		return;
	case 13:                                                             // DC_ENUMRESOLUTIONS
		if (output) {
			call.store<uint32_t>(output, uint32_t(settings->resolution()));
			call.store<uint32_t>(output + 4, uint32_t(settings->resolution()));
		}
		call.ret(1);
		return;
	case 16:                                                             // DC_PAPERNAMES
		for (size_t index = 0; output && index < papers.size(); ++index)
			name_at(index, 64, papers[index].name);
		call.ret(papers.size());
		return;
	case 17: call.ret(90); return;                                       // DC_ORIENTATION
	case 18: call.ret(999); return;                                      // DC_COPIES
	case 32: call.ret(1); return;                                        // DC_COLORDEVICE
	default: call.ret(failed_capability); return;
	}
}

// GetPrinter(printer, level, buffer, size, needed).
void get_printer(ApiCall &call, bool wide)
{
	constexpr uint32_t local = 0x40;
	const auto printer = printer_of(call);
	if (!printer)
		return;
	const auto mode = PrinterSettings{}.mode(printer->name, wide);
	Records records(call, wide);
	switch (call.u32(1)) {
	case 1:
		records.number(0x00800000).text(printer->name).text(printer->name).text("");
		break;
	case 2:
		records.pointer(0).text(printer->name).text("").text(port_name).text(driver_name).text("").text("").block(mode).text("").text(processor_name)
			.text("RAW").text("").pointer(0).number(local).number(1).number(1).number(0).number(0).number(0).number(0).number(0);
		break;
	case 4:
		records.text(printer->name).pointer(0).number(local);
		break;
	case 5:
		records.text(printer->name).text(port_name).number(local).number(15000).number(45000);
		break;
	case 6:
		records.number(0);
		break;
	case 7:
		records.pointer(0).number(4);  // DSPRINT_UNPUBLISH
		break;
	case 8: case 9:
		records.block(mode);
		break;
	default:
		call.fail(error_invalid_level);
		return;
	}
	records.end();
	records.store(call[2], call.u32(3), call[4]);
}

// GetPrinterDriver(printer, environment, level, buffer, size, needed).
void get_driver(ApiCall &call, bool wide)
{
	if (!printer_of(call))
		return;
	const uint32_t level = call.u32(2);
	if (!level || level > 3) {
		call.fail(error_invalid_level);
		return;
	}
	const std::string folder = "C:\\windows\\system32\\spool\\drivers\\x64\\3\\";
	Records records(call, wide);
	if (level > 1)
		records.number(3);
	records.text(driver_name);
	if (level > 1)
		records.text(call.pointer_width() == 4 ? "Windows NT x86" : "Windows x64").text(folder + "ravenpdf.dll").text(folder + "ravenpdf.ppd").text(folder + "ravenui.dll");
	if (level > 2)
		records.text("").pointer(0).text("").text("RAW");
	records.end();
	records.store(call[3], call.u32(4), call[5]);
}

// FORM_INFO_1: whether it is built in, its name, its size and the part that takes ink, in thousandths of a millimetre.
void add_form(Records &records, const Paper &paper)
{
	const uint32_t across = uint32_t(paper.width) * 100, down = uint32_t(paper.height) * 100;
	records.number(1).text(paper.name).number(across).number(down).number(0).number(0).number(across).number(down);
	records.end();
}

}

void register_spooler_api(ApiRegistry &registry)
{
	for (const bool wide : {true, false}) {
		const std::string letter = wide ? "W" : "A";
		registry.add("DocumentProperties" + letter, 6, [wide](ApiCall &call) { document_properties(call, wide); });
		registry.add("DeviceCapabilities" + letter, 5, [wide](ApiCall &call) { capabilities(call, wide); });
		registry.add("GetPrinter" + letter, 5, [wide](ApiCall &call) { get_printer(call, wide); });
		registry.add("GetPrinterDriver" + letter, 6, [wide](ApiCall &call) { get_driver(call, wide); });
		// EnumForms(printer, level, buffer, size, needed, count) and GetForm(printer, name, level, buffer, size, needed).
		registry.add("EnumForms" + letter, 6, [wide](ApiCall &call) {
			if (!printer_of(call))
				return;
			if (call.u32(1) != 1) {
				call.fail(error_invalid_level);
				return;
			}
			Records records(call, wide);
			for (const auto &paper : printer_papers())
				add_form(records, paper);
			const bool stored = records.store(call[2], call.u32(3), call[4]);
			if (call[5])
				call.store<uint32_t>(call[5], stored ? uint32_t(printer_papers().size()) : 0);
		});
		registry.add("GetForm" + letter, 6, [wide](ApiCall &call) {
			if (!printer_of(call))
				return;
			const auto name = text_of(call, call[1], wide);
			for (const auto &paper : printer_papers())
				if (equal_fold(from_utf8(paper.name), name)) {
					Records records(call, wide);
					add_form(records, paper);
					records.store(call[3], call.u32(4), call[5]);
					return;
				}
			call.fail(error_invalid_form);
		});
		// A job leaves for the printer's target as soon as it ends, so none waits in the queue.
		registry.add("GetJob" + letter, 6, [](ApiCall &call) {
			if (printer_of(call))
				call.fail(error_invalid_parameter);
		});
		registry.add("SetJob" + letter, 5, [](ApiCall &call) {
			if (printer_of(call))
				call.fail(error_invalid_parameter);
		});
		registry.add("EnumJobs" + letter, 8, [](ApiCall &call) {
			if (!printer_of(call))
				return;
			for (const size_t at : {6, 7})
				if (call[at])
					call.store<uint32_t>(call[at], 0);
			call.ret(1);
		});
		// The person sets the printers up, not the program.
		registry.add("SetPrinter" + letter, 4, [](ApiCall &call) {
			if (printer_of(call))
				call.fail(error_access_denied);
		});
		registry.add("AddPrinter" + letter, 3, [](ApiCall &call) { call.fail(error_access_denied); });
		registry.add("SetDefaultPrinter" + letter, 1, [wide](ApiCall &call) {
			const auto name = text_of(call, call[0], wide);
			if (name.empty() ? !sandbox().printers().empty() : find_printer(name).has_value())
				call.ret(1);
			else
				call.fail(error_invalid_printer);
		});
	}
	registry.add("DeletePrinter", 1, [](ApiCall &call) {
		if (printer_of(call))
			call.fail(error_access_denied);
	});
	// The printers do not change while a program runs.
	registry.add("FindFirstPrinterChangeNotification", 4, [](ApiCall &call) { call.fail(error_not_implemented, UINT64_MAX); });
	registry.add("FindNextPrinterChangeNotification", 4, [](ApiCall &call) { call.fail(error_invalid_handle); });
	registry.add("FindClosePrinterChangeNotification", 1, [](ApiCall &call) { call.fail(error_invalid_handle); });
	registry.add("FlushPrinter", 5, [](ApiCall &call) { call.fail(error_invalid_handle); });
	// ExtDeviceMode(window, driver, output, device, port, input, profile, mode), from before DocumentProperties.
	registry.add("ExtDeviceMode", 8, [](ApiCall &call) {
		auto inner = call.with({call[0], 0, call[3], call[2], call[5], call[7]});
		document_properties(inner, false);
		call.ret(inner.result);
	});
	// Nothing comes back from a printer, and its document is not a file a program may write.
	registry.add("ReadPrinter", 4, [](ApiCall &call) {
		if (call[3])
			call.store<uint32_t>(call[3], 0);
		if (printer_of(call))
			call.fail(error_invalid_handle);
	});
	registry.add("SeekPrinter", 6, [](ApiCall &call) { call.fail(error_invalid_handle); });
	registry.add("GetSpoolFileHandle", 1, [](ApiCall &call) { call.fail(error_no_document, UINT64_MAX); });
	registry.add("XcvDataW", 8, [](ApiCall &call) { call.fail(error_invalid_handle); });
	registry.add("FreePrinterNotifyInfo", 1, [](ApiCall &call) { call.ret(0); });
	registry.add("PrinterProperties", 2, [](ApiCall &call) {
		if (printer_of(call))
			call.fail(error_not_implemented);
	});
	registry.add("ConnectToPrinterDlg", 2, [](ApiCall &call) { call.ret(0); });
	registry.add("SpoolerInit", 0, [](ApiCall &call) { call.ret(1); });
	registry.add("PerfOpen", 1, [](ApiCall &call) { call.ret(0); });
	registry.add("PerfCollect", 4, [](ApiCall &call) { call.ret(0); });
	registry.add("PerfClose", 0, [](ApiCall &call) { call.ret(0); });
	registry.add("ScheduleJob", 2, [](ApiCall &call) { call.fail(error_invalid_parameter); });
}

}
