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
	return !address ? std::u16string() : wide ? call.wide(address) : from_ansi(call.narrow(address), 1252);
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
