#include "api.h"
#include "mapping.h"
#include "gdi.h"
#include "printer.h"

#include <algorithm>
#include <new>
#include <stdexcept>

namespace raven {

uint32_t device_caps(const DesktopObjects &objects, const DesktopDC &dc, int32_t index)
{
	if (!objects.bitmap(dc.bitmap))
		throw uint32_t(6);
	if (dc.printer)
		return printer_caps(*dc.printer, index);
	const auto &screen = objects.nonclient_metrics();
	// Every context answers for the device it is compatible with, the display: a memory DC reports the screen, not the bitmap
	// selected into it, as Windows memory DCs do.
	switch (index) {
	case 2: return 1;                                             // TECHNOLOGY: DT_RASDISPLAY
	case 4: return uint32_t(int64_t(screen.screen_x) * 254 / (screen.dpi * 10));  // HORZSIZE in mm
	case 6: return uint32_t(int64_t(screen.screen_y) * 254 / (screen.dpi * 10));  // VERTSIZE
	case 8: return uint32_t(screen.screen_x);                     // HORZRES
	case 10: return uint32_t(screen.screen_y);                    // VERTRES
	case 12: return 32;                                           // BITSPIXEL
	case 14: return 1;                                            // PLANES
	case 24: return uint32_t(-1);                                 // NUMCOLORS: more than 8 bits per pixel
	case 28: return 0xff;                                         // CURVECAPS: every curve
	case 30: return 0xfe;                                         // LINECAPS: every line
	case 32: return 0xff;                                         // POLYGONALCAPS: every polygon
	case 34: return 0x7807;                                       // TEXTCAPS: OP_CHARACTER | OP_STROKE | CP_STROKE | UA | SO | RA | VA
	case 36: return 1;                                            // CLIPCAPS: CP_RECTANGLE
	// RC_BITBLT | RC_BITMAP64 | RC_GDI20_OUTPUT | RC_DI_BITMAP | RC_DIBTODEV | RC_BIGFONT | RC_STRETCHBLT | RC_FLOODFILL | RC_STRETCHDIB
	// | RC_DEVBITS, what a true-colour display reports.
	case 38: return 0x7e99;
	case 40: case 42: return 36;                                   // ASPECTX / ASPECTY
	case 44: return 51;                                           // ASPECTXY
	case 88: case 90: return screen.dpi;                          // LOGPIXELSX / LOGPIXELSY
	case 104: return 0;                                           // SIZEPALETTE: no palette device
	case 106: return 0;                                           // NUMRESERVED
	case 108: return 24;                                          // COLORRES
	default: return 0;
	}
}

bool NativeDesktop::caps_dispatch(std::string_view name)
{
	const bool caps = name == "GetDeviceCaps", rop = name == "SetROP2", layout = name == "SetLayout";
	if (!caps && !rop && !layout)
		return false;
	const auto args = process.api_arguments(2);
	uint64_t result = 0;
	try {
		auto *dc = objects.dc(args[0]);
		if (!dc)
			throw uint32_t(6);
		if (caps) {
			result = device_caps(objects, *dc, int32_t(uint32_t(args[1])));
		} else if (rop) {
			const auto mode = uint32_t(args[1]);
			if (mode < 1 || mode > 16)
				throw uint32_t(87);
			result = dc->rop2;
			dc->rop2 = mode;
		} else {
			// Right-to-left mirroring is not implemented, so only the default layout can be selected.
			if (uint32_t(args[1]) & ~8U)
				throw uint32_t(120);
		}
	} catch (uint32_t error) {
		environment.set_last_error(error);
		result = layout ? UINT32_MAX : 0;
	}
	process.return_api(result);
	return true;
}

}
