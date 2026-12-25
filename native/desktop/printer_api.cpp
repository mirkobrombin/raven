#include "api.h"
#include "gdi.h"
#include "printer.h"
#include "nt/text.h"

#include <algorithm>
#include <cstring>

// Device contexts that print. What a program draws between StartPage and EndPage lies on a bitmap of the sheet at the printer's resolution;
// EndPage puts it into the document, and EndDoc hands that to the printer's target as a PDF file.

namespace raven {

namespace {

constexpr uint32_t error_invalid_handle = 6, error_not_enough_memory = 8, error_invalid_parameter = 87, error_cancelled = 1223,
	error_invalid_printer = 1801;
// What StartDoc, StartPage and EndPage answer when they fail.
constexpr uint64_t spool_error = UINT32_MAX;
constexpr uint64_t blank_bitmap = 0x10000;

PrinterSettings settings_at(ApiCall &call, uint64_t address, bool wide, PrinterSettings settings = {})
{
	if (address) {
		const size_t size = call.load<uint16_t>(address + (wide ? 68 : 36));
		settings.merge(call.read(address, std::min<size_t>(size, wide ? PrinterSettings::wide_size : PrinterSettings::narrow_size)), wide);
	}
	return settings;
}

std::u16string text_at(ApiCall &call, uint64_t address, bool wide)
{
	return !address ? std::u16string() : wide ? call.wide(address) : from_ansi(call.narrow(address), system_ansi_page());
}

}

uint32_t printer_caps(const PrinterDevice &device, int32_t index)
{
	const auto [across, down] = device.settings.size();
	const auto [width, height] = device.settings.pixels();
	switch (index) {
	case 2: return 2;                                                // TECHNOLOGY: DT_RASPRINTER
	case 4: return uint32_t(across / 10);                            // HORZSIZE
	case 6: return uint32_t(down / 10);                              // VERTSIZE
	case 8: case 110: return uint32_t(width);                        // HORZRES, PHYSICALWIDTH: the whole sheet takes ink
	case 10: case 111: return uint32_t(height);                      // VERTRES, PHYSICALHEIGHT
	case 12: return 24;                                              // BITSPIXEL
	case 14: return 1;                                               // PLANES
	case 24: return uint32_t(-1);                                    // NUMCOLORS
	case 28: case 32: return 0xff;                                   // CURVECAPS, POLYGONALCAPS
	case 30: return 0xfe;                                            // LINECAPS
	case 34: return 0x7807;                                          // TEXTCAPS
	case 36: return 1;                                               // CLIPCAPS
	case 38: return 0x7e99;                                          // RASTERCAPS, as the display's
	case 40: case 42: case 88: case 90: return uint32_t(device.settings.resolution());  // ASPECTX, ASPECTY, LOGPIXELSX, LOGPIXELSY
	case 44: return uint32_t(device.settings.resolution() * 1414 / 1000);  // ASPECTXY
	case 108: return 24;                                             // COLORRES
	default: return 0;                                               // PHYSICALOFFSETX and Y, the scaling factors and the rest
	}
}

// CreateDC(driver, device, port, mode): a printer by its name, which some programs give as the driver; anything else is the display.
uint64_t NativeDesktop::open_device(ApiCall &call, bool wide)
{
	const auto driver = text_at(call, call[0], wide), device = text_at(call, call[1], wide);
	auto printer = find_printer(device);
	if (!printer)
		printer = find_printer(driver);
	if (!printer) {
		if (equal_fold(driver, u"WINSPOOL")) {
			environment.set_last_error(error_invalid_printer);
			return 0;
		}
		return create_dc(0);
	}
	const auto handle = create_dc(0);
	if (auto *dc = handle ? objects.dc(handle) : nullptr) {
		dc->printer = std::make_shared<PrinterDevice>(PrinterDevice{*printer, settings_at(call, call[3], wide)});
		dc->printing = true;
	}
	return handle;
}

bool NativeDesktop::end_page(uint64_t handle)
{
	auto *dc = objects.dc(handle);
	if (!dc || !dc->printer->page_open)
		return false;
	const auto device = dc->printer;
	const auto page = dc->bitmap;
	auto *bitmap = objects.bitmap(page);
	const auto pixels = bitmap->pixels();
	if (device->settings.color == 1)
		for (size_t at = 0; at + 4 <= pixels.size(); at += 4)
			pixels[at] = pixels[at + 1] = pixels[at + 2] = uint8_t((pixels[at] * 29 + pixels[at + 1] * 150 + pixels[at + 2] * 77) >> 8);
	device->document->add_page(pixels, int32_t(bitmap->width), int32_t(bitmap->height), device->settings.resolution());
	drop_page(handle);
	return true;
}

// The sheet's bitmap goes; the context keeps everything else that was selected and set.
void NativeDesktop::drop_page(uint64_t handle)
{
	auto *dc = objects.dc(handle);
	if (!dc || !dc->printer || !dc->printing || !dc->printer->page_open)
		return;
	dc->printer->page_open = false;
	const auto page = dc->bitmap;
	select(handle, blank_bitmap);
	delete_bitmap(page);
}

void NativeDesktop::register_printer_api(ApiRegistry &registry)
{
	for (const bool wide : {true, false}) {
		const std::string letter = wide ? "W" : "A";
		for (const char *name : {"CreateDC", "CreateIC"})
			registry.add(name + letter, 4, [this, wide](ApiCall &call) { call.ret(open_device(call, wide)); });
		// ResetDC(context, mode): new paper or a new direction, between pages.
		registry.add("ResetDC" + letter, 2, [this, wide](ApiCall &call) {
			auto *dc = objects.dc(call[0]);
			if (!dc || !dc->printer || dc->printer->page_open) {
				call.fail(dc ? error_invalid_parameter : error_invalid_handle);
				return;
			}
			dc->printer->settings = settings_at(call, call[1], wide, dc->printer->settings);
			call.ret(call[0]);
		});
		// StartDoc(context, DOCINFO): size, name, output file, data type. The person's choice of target stands over an output file.
		registry.add("StartDoc" + letter, 2, [this, wide](ApiCall &call) {
			auto *dc = objects.dc(call[0]);
			if (!dc || !dc->printer || !dc->printing || dc->printer->document || !call[1]) {
				call.fail(dc && dc->printer ? error_invalid_parameter : error_invalid_handle, spool_error);
				return;
			}
			dc->printer->title = to_utf8(text_at(call, call.load_pointer(call[1] + call.pointer_width()), wide));
			dc->printer->document.emplace();
			call.ret(1);
		});
	}
	const auto printing = [this](ApiCall &call) -> std::shared_ptr<PrinterDevice> {
		const auto *dc = objects.dc(call[0]);
		if (dc && dc->printer && dc->printing && dc->printer->document)
			return dc->printer;
		call.fail(error_invalid_handle, spool_error);
		return nullptr;
	};
	registry.add("StartPage", 1, [this, printing](ApiCall &call) {
		const auto device = printing(call);
		if (!device)
			return;
		if (device->page_open) {
			call.fail(error_invalid_parameter, spool_error);
			return;
		}
		const auto [width, height] = device->settings.pixels();
		const auto page = allocate_bitmap(uint32_t(width), uint32_t(height), 32, false, true);
		if (!page || !select(call[0], page)) {
			if (page)
				delete_bitmap(page);
			call.fail(error_not_enough_memory, spool_error);
			return;
		}
		const auto pixels = objects.bitmap(page)->pixels();
		std::fill(pixels.begin(), pixels.end(), uint8_t(0xff));
		device->page_open = true;
		call.ret(1);
	});
	const auto abort = [this](uint64_t handle, PrinterDevice &device) {
		drop_page(handle);
		device.document.reset();
	};
	// The program's abort routine is asked after each page whether to go on.
	registry.add("EndPage", 1, [this, printing, abort](ApiCall &call) {
		const auto device = printing(call);
		if (!device)
			return;
		if (!end_page(call[0])) {
			call.fail(error_invalid_parameter, spool_error);
			return;
		}
		if (device->abort_routine && invoke) {
			const uint64_t arguments[] = {call[0], 0};
			const auto result = invoke(device->abort_routine, arguments);
			if (result.stop != NativeStop::returned)
				throw result;
			if (!uint32_t(result.value)) {
				abort(call[0], *device);
				call.fail(error_cancelled, spool_error);
				return;
			}
		}
		call.ret(1);
	});
	registry.add("EndDoc", 1, [this, printing](ApiCall &call) {
		const auto device = printing(call);
		if (!device)
			return;
		// A page left open belongs to the document.
		end_page(call[0]);
		const auto document = std::move(*device->document);
		device->document.reset();
		if (document.pages() && !print_document(device->printer, document.finish(device->title), device->settings.copies)) {
			call.fail(error_invalid_printer, spool_error);
			return;
		}
		call.ret(1);
	});
	registry.add("AbortDoc", 1, [printing, abort](ApiCall &call) {
		if (const auto device = printing(call)) {
			abort(call[0], *device);
			call.ret(1);
		}
	});
	registry.add("SetAbortProc", 2, [this](ApiCall &call) {
		auto *dc = objects.dc(call[0]);
		if (!dc || !dc->printer) {
			call.fail(error_invalid_handle, spool_error);
			return;
		}
		dc->printer->abort_routine = call[1];
		call.ret(1);
	});
	// ExtEscape(context, code, input size, input, output size, output): QUERYESCSUPPORT finds only itself and GETTECHNOLOGY.
	registry.add("ExtEscape", 6, [this](ApiCall &call) {
		constexpr uint32_t query_support = 8, get_technology = 20;
		if (!objects.dc(call[0])) {
			call.fail(error_invalid_handle, spool_error);
			return;
		}
		if (call.u32(1) == query_support && call.i32(2) >= 4 && call[3]) {
			const auto asked = call.load<uint32_t>(call[3]);
			call.ret(asked == query_support || (asked == get_technology && objects.dc(call[0])->printer) ? 1 : 0);
			return;
		}
		if (call.u32(1) == get_technology && objects.dc(call[0])->printer && call[5]) {
			call.put_narrow(call[5], "PDF", size_t(std::max(call.i32(4), 0)));
			call.ret(1);
			return;
		}
		call.ret(0);
	});
	// Escape(context, code, size, input, output): the questions of programs older than GetDeviceCaps' answers.
	registry.add("Escape", 5, [this](ApiCall &call) {
		constexpr uint32_t query_support = 8, page_size = 12, page_offset = 13, scaling = 14;
		const auto *dc = objects.dc(call[0]);
		if (!dc) {
			call.fail(error_invalid_handle, spool_error);
			return;
		}
		const auto known = [dc](uint32_t code) { return code == query_support || (dc->printer && code >= page_size && code <= scaling); };
		const uint32_t code = call.u32(1);
		if (code == query_support) {
			call.ret(call[3] && known(call.load<uint16_t>(call[3])) ? 1 : 0);
			return;
		}
		if (!known(code) || !call[4]) {
			call.ret(0);
			return;
		}
		call.store<uint32_t>(call[4], code == page_size ? printer_caps(*dc->printer, 110) : 0);
		call.store<uint32_t>(call[4] + 4, code == page_size ? printer_caps(*dc->printer, 111) : 0);
		call.ret(1);
	});
}

}
